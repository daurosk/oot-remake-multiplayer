// The relay server's rules, driven without a network.

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop/protocol/difficulty.hpp"
#include "coop/protocol/join_password.hpp"
#include "coop/protocol/mod_world.hpp"
#include "coop/protocol/player_id.hpp"
#include "coop/protocol/traffic_crypto.hpp"
#include "player_id.hpp"
#include "session.hpp"
#include "world.hpp"

using namespace coop::protocol;
using namespace coop::server;
using Bytes = std::vector<std::uint8_t>;

namespace {

constexpr const char* kGameBuild = "e0f3ccfaf50065ae";

Bytes bytes_of(const Message& m) {
  Bytes out;
  REQUIRE(encode(m, out) == Error::none);
  return out;
}

Hello hello_from(const std::string& nickname) {
  Hello h;
  h.build_id = "coop hookshot v0.15.0";  // (a release: the Heroes vs Villains preflight checks it)
  h.game_build_id = kGameBuild;
  h.game_version = "1.1.1";
  h.nickname = nickname;
  // Every game since protocol 10 offers a key share (traffic_crypto.hpp).
  static const KeyPair game_keys = KeyPair::from_secret({7, 7, 7});
  h.key_share = game_keys.share();
  return h;
}

// design-hv-setup-menu-0144: every game's pack report and (empty, so hashed) mod list in, then the host's Start.
template <typename H>
void hv_start(H& h, std::initializer_list<ConnectionId> games, ConnectionId host = 1, std::uint8_t flags = 0) {
  for (const ConnectionId id : games) {
    h.receive(id, HvReady{kHvReadySpirit | kHvReadyKinds, 0}, kChannelSession);
    h.receive(id, ModList{0, {}}, kChannelSession);
  }
  h.receive(host, HvSetup{HvStage::started, 0, flags, {}, {}}, kChannelSession);
}

struct Sent {
  ConnectionId to;
  std::uint8_t channel;
  Message message;
};

// Runs the session and splits what it asked for into decoded sends and
// disconnects.
struct Harness {
  static constexpr const char* kTestPassword = "test-pass";
  bool auto_answer;      // declared before session: the constructor sets these first
  std::string password;
  Session session;
  std::vector<Sent> sent;
  std::vector<ConnectionId> dropped;
  std::vector<ConnectionId> dropped_now;   // of those: closed at once (DisconnectAction::now)
  // Connections the session switched to encrypted traffic (EncryptAction).
  std::vector<ConnectionId> encrypted;
  // The server's key share sent with each JOIN_CHALLENGE nonce.
  std::map<JoinNonce, KeyShare> server_shares;

  // The game's JOIN_PROOF for `nonce` (bound to both key shares, as
  // hello_from's game sends it). A nonce never sent gets a zero share.
  JoinProofBytes proof(const std::string& password, const JoinNonce& nonce) const {
    auto it = server_shares.find(nonce);
    const KeyShare server = it != server_shares.end() ? it->second : KeyShare{};
    return join_proof(password, nonce, *hello_from("x").key_share, server);
  }
  // The REJOIN_TOKEN each connection was sent last (right after WELCOME).
  std::map<ConnectionId, RejoinTokenBytes> tokens;
  // The Lobby: the player key each connection's game seals into its
  // JOIN_PROOF (none: a game without one), and the HELLO and JOIN_CHALLENGE
  // packets its traffic keys come from.
  std::map<ConnectionId, PlayerKey> player_keys;
  std::map<ConnectionId, Bytes> hello_packets, challenge_packets;
  // design-perma-ban-0144: a new game's player id (its secret, its PC's hardened parts, its old raw key) per
  // connection: after a HOST_ID that checks it sends PLAYER_ID, then a JOIN_PROOF without the raw key, as the client
  // does. The HOST_IDs each connection was sent (kept out of `sent`), and the PLAYER_ID bytes sent last per connection.
  struct GameId {
    IdSeed secret{};
    std::vector<PcHardened> pcs;
    std::optional<PlayerKey> old_key;
  };
  std::map<ConnectionId, GameId> game_ids;
  std::map<ConnectionId, HostId> host_ids;
  std::map<ConnectionId, Bytes> player_id_sent;
  std::map<ConnectionId, Bytes> player_id_override;   // sent as this connection's PLAYER_ID instead (a copy)
  // Every DIFFICULTY sent since the last clear(), in order (not in `sent`).
  std::vector<std::pair<ConnectionId, Difficulty>> difficulties;
  std::vector<std::size_t> difficulty_at;  // of each: how many of `sent` came before it
  // Every SCENE_ENEMIES sent since the last clear() (not in `sent`: one goes with every join and scene entry), and
  // whether one with no scene came before that connection's first DIFFICULTY.
  std::vector<std::pair<ConnectionId, SceneEnemies>> scene_counts;
  std::set<ConnectionId> scene_counts_said, difficulty_first;
  std::vector<SceneEnemies> scene_counts_to(ConnectionId id) const {
    std::vector<SceneEnemies> out;
    for (const auto& [to, m] : scene_counts) {
      if (to == id) out.push_back(m);
    }
    return out;
  }
  std::vector<Difficulty> difficulty_to(ConnectionId id) const {
    std::vector<Difficulty> out;
    for (const auto& [to, d] : difficulties) {
      if (to == id) out.push_back(d);
    }
    return out;
  }
  std::uint64_t now = 1'000'000;

  // Every session has a join password (there is no plain way in). A config
  // without one gets kTestPassword, and the harness answers each challenge
  // with its right proof at once, so the tests that are not about the
  // password see HELLO -> WELCOME as before (the challenge is kept out of
  // `sent`). A config with its own password is driven by hand.
  // The owner hold after a start (SessionConfig::owner_hold_us) is off unless
  // a test asks for it: the object tests see the first lister own at once.
  // The seed gate (SessionConfig::seed_gate) is off unless a test asks for it: the tests that are not about mods join
  // players who send no MOD_LIST.
  explicit Harness(SessionConfig config = {}, bool owner_hold = false, bool seed_gate = false)
      : auto_answer(config.join_password.empty()),
        password(auto_answer ? std::string(kTestPassword) : config.join_password),
        session(with_join_password(
            gate(owner_hold ? std::move(config) : hold_off(std::move(config)), seed_gate), password)) {}

  static SessionConfig gate(SessionConfig config, bool on) {
    config.seed_gate = on;
    return config;
  }

  static SessionConfig hold_off(SessionConfig config) {
    config.owner_hold_us = 0;
    return config;
  }

  static SessionConfig with_join_password(SessionConfig config, const std::string& password) {
    config.join_password = password;
    return config;
  }

  // Lets the clock run, ticking every 250 ms as the rules do.
  void run(std::uint64_t us) {
    for (std::uint64_t t = 0; t < us; t += 250'000) {
      now += 250'000;
      session.tick(now);
      collect();
    }
  }

  void collect() {
    for (Action& a : session.take_actions()) {
      if (auto* s = std::get_if<SendAction>(&a)) {
        Message m;
        REQUIRE(decode(s->bytes, m) == Error::none);
        // What the server sends must pass a client's own check.
        CHECK(check_received(m, Sender::server, s->channel) == Error::none);
        // Kept apart, so the tests that count what a joiner is sent need not
        // count it (see tokens).
        if (const auto* token = std::get_if<RejoinToken>(&m)) {
          CHECK(s->channel == kChannelSession);
          tokens[s->to] = token->token;
          continue;
        }
        // Kept apart as well: every joiner is told the difficulty, and the
        // others when a player more or less moves the automatic scaler.
        if (const auto* difficulty = std::get_if<Difficulty>(&m)) {
          CHECK(s->channel == kChannelSession);
          difficulties.push_back({s->to, *difficulty});
          difficulty_at.push_back(sent.size());
          if (!scene_counts_said.contains(s->to)) difficulty_first.insert(s->to);
          continue;
        }
        if (const auto* count = std::get_if<SceneEnemies>(&m)) {
          CHECK(s->channel == kChannelSession);
          scene_counts.push_back({s->to, *count});
          scene_counts_said.insert(s->to);
          continue;
        }
        // Kept apart too (design-reset-fence-seq-0144): every joiner is told the room and load number. `at`: how many
        // messages had been sent before it, so a test can check it came before the snapshot.
        if (const auto* load = std::get_if<FlagLoad>(&m)) {
          CHECK(s->channel == kChannelProgress);
          loads.push_back({s->to, *load, sent.size()});
          continue;
        }
        if (const auto* host_id = std::get_if<HostId>(&m)) {
          host_ids[s->to] = *host_id;
          continue;
        }
        if (const auto* challenge = std::get_if<JoinChallenge>(&m)) {
          if (challenge->key_share) server_shares[challenge->nonce] = *challenge->key_share;
          challenge_packets[s->to] = s->bytes;
          if (auto_answer) {
            to_answer.emplace_back(s->to, challenge->nonce);
            continue;
          }
        }
        sent.push_back({s->to, s->channel, m});
      } else if (auto* d = std::get_if<DisconnectAction>(&a)) {
        dropped.push_back(d->who);
        if (d->now) dropped_now.push_back(d->who);
      } else {
        encrypted.push_back(std::get<EncryptAction>(a).who);
      }
    }
    // The game's answer, as a real one sends it right after the challenge.
    std::vector<std::pair<ConnectionId, JoinNonce>> answer = std::move(to_answer);
    to_answer.clear();
    for (const auto& [id, nonce] : answer) {
      JoinProof p{proof(password, nonce)};
      static const KeyPair game_keys = KeyPair::from_secret({7, 7, 7});  // hello_from's
      const auto game_id = game_ids.find(id);
      const auto host_id = host_ids.find(id);
      if (const auto copy = player_id_override.find(id); copy != player_id_override.end()) {
        session.received(id, kChannelSession, copy->second, now);
      }
      if (game_id != game_ids.end() && host_id != host_ids.end() &&
          host_join_signed(host_id->second.host_key, host_id->second.signature, nonce, *hello_from("x").key_share,
                           server_shares.at(nonce))) {
        const auto keys = derive_traffic_keys(game_keys, server_shares.at(nonce), password, hello_packets[id],
                                              challenge_packets[id], /*is_server=*/false);
        REQUIRE(keys);
        const PlayerIdBody body =
            make_player_id(game_id->second.secret, host_id->second.host_key, nonce, *hello_from("x").key_share,
                           server_shares.at(nonce), game_id->second.pcs, game_id->second.old_key);
        const PlayerId pid{seal_player_id(keys->send, player_id_bytes(body))};
        player_id_sent[id] = bytes_of(pid);
        session.received(id, kChannelSession, player_id_sent[id], now);
      } else if (const auto key = player_keys.find(id); key != player_keys.end()) {
        const auto keys = derive_traffic_keys(game_keys, server_shares.at(nonce), password, hello_packets[id],
                                              challenge_packets[id], /*is_server=*/false);
        REQUIRE(keys);
        p.player_key = seal_player_key(keys->send, key->second);
      }
      session.received(id, kChannelSession, bytes_of(p), now);
      collect();
    }
  }
  std::vector<std::pair<ConnectionId, JoinNonce>> to_answer;
  struct LoadSent {
    ConnectionId to;
    FlagLoad load;
    std::size_t at;
  };
  std::vector<LoadSent> loads;  // every FLAG_LOAD sent, not cleared by clear()
  // The server's room, as its first FLAG_LOAD to a joiner said it.
  std::uint32_t room() const {
    REQUIRE(!loads.empty());
    return loads.front().load.room;
  }

  void connect(ConnectionId id, std::optional<std::uint32_t> address = std::nullopt,
               std::optional<std::uint16_t> port = std::nullopt) {
    REQUIRE(session.connected(id, now, address, port));
    collect();
  }

  void receive(ConnectionId id, const Message& m, std::uint8_t channel) {
    if (std::holds_alternative<Hello>(m)) hello_packets[id] = bytes_of(m);
    session.received(id, channel, bytes_of(m), now);
    collect();
  }

  void receive_raw(ConnectionId id, const Bytes& b, std::uint8_t channel) {
    session.received(id, channel, b, now);
    collect();
  }

  // Connects and joins a player; returns the WELCOME.
  Welcome join(ConnectionId id, const std::string& nickname,
               std::optional<std::uint32_t> address = std::nullopt,
               std::optional<std::uint16_t> port = std::nullopt) {
    connect(id, address, port);
    receive(id, hello_from(nickname), kChannelSession);
    for (const Sent& s : to(id)) {
      if (const auto* w = std::get_if<Welcome>(&s.message)) return *w;
    }
    FAIL("no WELCOME");
    return {};
  }

  std::vector<Sent> to(ConnectionId id) const {
    std::vector<Sent> out;
    for (const Sent& s : sent) {
      if (s.to == id) out.push_back(s);
    }
    return out;
  }

  void clear() {
    sent.clear();
    dropped.clear();
    difficulties.clear();
    difficulty_at.clear();
    scene_counts.clear();
  }
};

template <typename T>
std::optional<T> only_message_to(const Harness& h, ConnectionId id) {
  auto msgs = h.to(id);
  REQUIRE(msgs.size() == 1);
  if (const auto* m = std::get_if<T>(&msgs[0].message)) return *m;
  return std::nullopt;
}

}  // namespace

TEST_CASE("the first player is welcomed as player 1 with nobody else in") {
  Harness h;
  Welcome w = h.join(1, "Link");
  CHECK(w.player_number == 1);
  CHECK(w.players.empty());
  CHECK(w.tick_rate == 60);
  CHECK(w.server_time_us == h.now);
  CHECK(h.session.player_count() == 1);
  CHECK(h.dropped.empty());
}

TEST_CASE("a second player sees the first, and the first is told of the second") {
  Harness h;
  h.join(1, "Link");
  h.clear();
  Welcome w = h.join(2, "Zelda");
  CHECK(w.player_number == 2);
  REQUIRE(w.players.size() == 1);
  CHECK(w.players[0] == PlayerInfo{1, "Link"});

  const auto joined = only_message_to<PlayerJoined>(h, 1);
  REQUIRE(joined.has_value());
  CHECK(*joined == PlayerJoined{2, "Zelda"});
  CHECK(h.to(1)[0].channel == kChannelSession);
}

TEST_CASE("a fifth player is refused as server full and dropped") {
  SessionConfig four;
  four.max_players = 4;  // the old cap; the default is 16 (below)
  Harness h(four);
  for (ConnectionId id = 1; id <= 4; ++id) h.join(id, "p" + std::to_string(id));
  h.clear();

  h.connect(5);
  h.receive(5, hello_from("p5"), kChannelSession);
  const auto refused = only_message_to<Refused>(h, 5);
  REQUIRE(refused.has_value());
  CHECK(refused->reason == RefuseReason::server_full);
  REQUIRE(h.dropped.size() == 1);
  CHECK(h.dropped[0] == 5);
  CHECK(h.session.player_count() == 4);
  // Nobody else heard of it.
  for (ConnectionId id = 1; id <= 4; ++id) CHECK(h.to(id).empty());

  // Anything more from it is ignored and counted.
  h.receive(5, Chat{0, "let me in"}, kChannelSession);
  CHECK(h.sent.size() == 1);
  CHECK(h.session.stats().after_refused == 1);
}

TEST_CASE("a wrong protocol version is refused, even when the rest cannot be read") {
  Harness h;
  h.connect(1);
  // A HELLO of version 99 (not ours) whose body is just the version: unreadable as v0.
  Bytes b = {1, 0, 2, 0, 99, 0};
  h.receive_raw(1, b, kChannelSession);
  const auto refused = only_message_to<Refused>(h, 1);
  REQUIRE(refused.has_value());
  CHECK(refused->reason == RefuseReason::wrong_protocol_version);
  CHECK(h.dropped == std::vector<ConnectionId>{1});
  CHECK(h.session.player_count() == 0);
}

TEST_CASE("a 0.11.5 game (protocol 14) is refused by a 0.11.6 server at HELLO (#196 node keys)") {
  // 0.11.6's PLATFORM_CLOCK may carry GroundControl node keys, which a protocol 14 reader refuses as bad_value: the
  // two releases may not play together, so the version went up and the HELLO is refused with the update note.
  static_assert(kProtocolVersion >= 15);
  Harness h;
  h.connect(1);
  h.clear();
  Hello hello = hello_from("Link");
  hello.protocol_version = 14;
  h.receive(1, hello, kChannelSession);
  const auto refused = only_message_to<Refused>(h, 1);
  REQUIRE(refused.has_value());
  CHECK(refused->reason == RefuseReason::wrong_protocol_version);
  CHECK_FALSE(only_message_to<Welcome>(h, 1).has_value());
  CHECK(h.session.player_count() == 0);
}

TEST_CASE("the server's log says which side of a version refusal is older") {
  std::vector<std::string> lines;
  SessionConfig config;
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  Harness h(config);
  h.connect(1);
  Bytes older = {1, 0, 2, 0, 1, 0};  // a HELLO of protocol 1
  h.receive_raw(1, older, kChannelSession);
  REQUIRE(lines.size() == 1);
  CHECK(lines[0].find("protocol 1, older than this server's") != std::string::npos);
  CHECK(lines[0].find("that player runs Update.bat") != std::string::npos);

  h.connect(2);
  const auto newer = static_cast<std::uint8_t>(kProtocolVersion + 1);
  Bytes b = {1, 0, 2, 0, newer, 0};
  h.receive_raw(2, b, kChannelSession);
  REQUIRE(lines.size() == 2);
  CHECK(lines[1].find("newer than this server's") != std::string::npos);
  CHECK(lines[1].find("run Update.bat in this kit") != std::string::npos);
}

TEST_CASE("a game build other than the session's is refused") {
  SUBCASE("set on the command line") {
    SessionConfig config;
    config.game_build_id = "something else";
    Harness h(config);
    h.connect(1);
    h.receive(1, hello_from("Link"), kChannelSession);
    const auto refused = only_message_to<Refused>(h, 1);
    REQUIRE(refused.has_value());
    CHECK(refused->reason == RefuseReason::wrong_game_build);
  }
  SUBCASE("decided by the first player") {
    Harness h;
    h.join(1, "Link");
    h.clear();
    h.connect(2);
    Hello other = hello_from("Zelda");
    other.game_build_id = "0000000000000000";
    h.receive(2, other, kChannelSession);
    const auto refused = only_message_to<Refused>(h, 2);
    REQUIRE(refused.has_value());
    CHECK(refused->reason == RefuseReason::wrong_game_build);
  }
}

TEST_CASE("another co-op release on the same protocol joins, an older or a newer one, and the log says so") {
  // (owner, 2026-11-21: refused only when the wire data differs, which the protocol version says)
  for (const char* other : {"coop hookshot v0.11.6", "coop hookshot v0.11.8-3-gab12cd34"}) {
    CAPTURE(other);
    std::vector<std::string> lines;
    SessionConfig config;
    config.log = [&lines](const std::string& line) { lines.push_back(line); };
    Harness h(config);
    h.connect(1);
    Hello host = hello_from("Link");
    host.build_id = "coop hookshot v0.11.7-86-gab12cd34";
    h.receive(1, host, kChannelSession);
    REQUIRE(h.session.player_count() == 1);
    h.clear();
    h.connect(2);
    Hello guest = hello_from("Zelda");
    guest.build_id = other;
    h.receive(2, guest, kChannelSession);
    bool refused = false;
    for (const Sent& sent : h.to(2)) refused = refused || std::holds_alternative<Refused>(sent.message);
    CHECK_FALSE(refused);
    CHECK(h.session.player_count() == 2);
    CHECK(std::any_of(lines.begin(), lines.end(), [](const std::string& l) {
      return l.find("joins the host's v0.11.7") != std::string::npos;
    }));
  }
}

TEST_CASE("a protocol refusal names the host's co-op release in the log, with Update.bat") {
  std::vector<std::string> lines;
  SessionConfig config;
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  Harness h(config);
  h.connect(1);
  Hello host = hello_from("Link");
  host.build_id = "coop hookshot v0.11.8";
  h.receive(1, host, kChannelSession);
  REQUIRE(h.session.player_count() == 1);
  lines.clear();
  h.connect(2);
  Bytes older = {1, 0, 2, 0, 1, 0};  // a HELLO of protocol 1
  h.receive_raw(2, older, kChannelSession);
  CHECK(std::any_of(lines.begin(), lines.end(), [](const std::string& l) {
    return l.find("the host runs co-op v0.11.8") != std::string::npos && l.find("Update.bat") != std::string::npos;
  }));
  CHECK(h.session.player_count() == 1);
}

TEST_CASE("the same co-op release joins whatever its commit, and a build naming none is let in") {
  Harness h;
  h.connect(1);
  Hello host = hello_from("Link");
  host.build_id = "coop hookshot v0.11.7-86-gab12cd34";
  h.receive(1, host, kChannelSession);
  const char* others[] = {"coop hookshot v0.11.7", "coop hookshot v0.11.7-90-gffffffff-dirty",
                          "coop hookshot b614270-dirty (Navi)"};
  ConnectionId id = 2;
  for (const char* other : others) {
    CAPTURE(other);
    h.connect(id);
    Hello guest = hello_from("P" + std::to_string(id));
    guest.build_id = other;
    h.receive(id, guest, kChannelSession);
    bool refused = false;
    for (const Sent& sent : h.to(id)) refused = refused || std::holds_alternative<Refused>(sent.message);
    CHECK_FALSE(refused);
    ++id;
  }
  CHECK(h.session.player_count() == 4);
}

TEST_CASE("the session's co-op release is the first player's, and goes with the last") {
  Harness h;
  h.connect(1);
  Hello first = hello_from("Link");
  first.build_id = "coop hookshot v0.11.6";
  h.receive(1, first, kChannelSession);
  REQUIRE(h.session.player_count() == 1);
  h.session.disconnected(1, h.now);
  REQUIRE(h.session.player_count() == 0);
  h.clear();
  h.connect(2);
  Hello next = hello_from("Zelda");
  next.build_id = "coop hookshot v0.11.7";
  h.receive(2, next, kChannelSession);
  bool refused = false;
  for (const Sent& sent : h.to(2)) refused = refused || std::holds_alternative<Refused>(sent.message);
  CHECK_FALSE(refused);
  CHECK(h.session.player_count() == 1);
}

TEST_CASE("crossplay: players on different clients of the same game build share one session") {
  // docs/crossplay.md: what a game runs the module in (this kit's Longshot, Hookshot, another launcher's build) is
  // never a reason to refuse it; only the protocol version, the game build and the join password are.
  std::vector<std::string> lines;
  SessionConfig config;
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  Harness h(config);
  // (the Longshot kit's module, Navi's build of it, a Hookshot build, and the Fritchii emulator: stage 1)
  const char* clients[] = {"coop hookshot 0.11.3", "coop hookshot b614270-dirty (Navi)", "coop hookshot longshot-mirror-v3.0.0-rc.5",
                           "coop fritchii-v5 0.11.3"};
  for (ConnectionId id = 1; id <= 4; ++id) {
    h.connect(id);
    Hello hello = hello_from(id == 1 ? "Link" : id == 2 ? "Zelda" : id == 3 ? "Saria" : "Darunia");
    hello.build_id = clients[id - 1];
    h.receive(id, hello, kChannelSession);
    bool welcomed = false, refused = false;
    for (const Sent& s : h.to(id)) {
      welcomed = welcomed || std::holds_alternative<Welcome>(s.message);
      refused = refused || std::holds_alternative<Refused>(s.message);
    }
    CHECK(welcomed);
    CHECK_FALSE(refused);
  }
  CHECK(h.session.player_count() == 4);
  // The server's log names each player's client, so a desync between two clients can be told apart
  const auto joined_by = [&lines](const std::string& text) {
    return std::any_of(lines.begin(), lines.end(), [&text](const std::string& l) { return l.find(text) != std::string::npos; });
  };
  CHECK(joined_by("joined: Link (client: coop hookshot 0.11.3)"));
  CHECK(joined_by("joined: Zelda (client: coop hookshot b614270-dirty (Navi))"));
  CHECK(joined_by("joined: Saria (client: coop hookshot longshot-mirror-v3.0.0-rc.5)"));
  CHECK(joined_by("joined: Darunia (client: coop fritchii-v5 0.11.3)"));
}

TEST_CASE("crossplay: a client's name in the log is printable and short, whatever another game sends") {
  CHECK(Session::client_label("") == "unnamed");
  CHECK(Session::client_label("a\nb\x01" "c\x7f") == "abc");
  CHECK(Session::client_label(std::string(200, 'x')).size() == 48);
  CHECK(Session::client_label("hookshot 0.11.3") == "hookshot 0.11.3");
}

TEST_CASE("a nickname in use is refused as name taken, a blank one as bad name") {
  Harness h;
  h.join(1, "Link");
  h.clear();
  const std::pair<const char*, RefuseReason> cases[] = {
      {"Link", RefuseReason::name_taken},
      {"LINK", RefuseReason::name_taken},
      {" ", RefuseReason::bad_name},
      {"   ", RefuseReason::bad_name}};
  ConnectionId id = 10;
  for (const auto& [name, reason] : cases) {
    CAPTURE(name);
    ++id;
    h.connect(id);
    h.receive(id, hello_from(name), kChannelSession);
    const auto refused = only_message_to<Refused>(h, id);
    REQUIRE(refused.has_value());
    CHECK(refused->reason == reason);
    h.clear();
  }
  CHECK(h.session.player_count() == 1);
}

TEST_CASE("a HELLO with a bad nickname is dropped and counted, never welcomed") {
  Harness h;
  h.connect(1);
  // Encode a valid HELLO, then turn its nickname's 'L' into a control
  // character the codec refuses.
  Hello hello = hello_from("Link");
  hello.key_share.reset();  // so the nickname ends the packet
  Bytes b = bytes_of(hello);
  b[b.size() - 4] = 0x01;
  h.receive_raw(1, b, kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().errors(Error::bad_utf8) +
            h.session.stats().errors(Error::bad_value) ==
        1);
  CHECK(h.session.player_count() == 0);
}

TEST_CASE("a player who leaves is reported to the others and frees the number") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();

  h.session.disconnected(2, h.now);
  h.collect();
  for (ConnectionId id : {1u, 3u}) {
    const auto left = only_message_to<PlayerLeft>(h, id);
    REQUIRE(left.has_value());
    CHECK(*left == PlayerLeft{2, LeaveReason::left});
  }
  CHECK(h.session.player_count() == 2);

  h.clear();
  Welcome w = h.join(4, "Darunia");
  CHECK(w.player_number == 2);
  CHECK(w.players.size() == 2);
}

// Stray (2026-11-12): after a server restart the games came back in the order
// they noticed it, so A (was 1) became 2 and B (was 2) became 1. With their
// previous numbers in HELLO (protocol 10) they keep them.
TEST_CASE("a restarted server gives each game back its previous number when free") {
  Harness h;
  Hello b = hello_from("B");
  b.previous_number = 2;
  h.connect(1);
  h.receive(1, b, kChannelSession);
  Welcome wb;
  for (const auto& s : h.to(1)) {
    if (const auto* w = std::get_if<Welcome>(&s.message)) wb = *w;
  }
  CHECK(wb.player_number == 2);  // B came back first, still 2
  Hello a = hello_from("A");
  a.previous_number = 1;
  h.connect(2);
  h.receive(2, a, kChannelSession);
  Welcome wa;
  for (const auto& s : h.to(2)) {
    if (const auto* w = std::get_if<Welcome>(&s.message)) wa = *w;
  }
  CHECK(wa.player_number == 1);
  // A number already taken is not given twice: the lowest free one instead.
  Hello c = hello_from("C");
  c.previous_number = 1;
  h.connect(3);
  h.receive(3, c, kChannelSession);
  Welcome wc;
  for (const auto& s : h.to(3)) {
    if (const auto* w = std::get_if<Welcome>(&s.message)) wc = *w;
  }
  CHECK(wc.player_number == 3);
}

TEST_CASE("relayed messages carry the sender's real number, on the channel they came in on") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();

  PlayerSample sample;
  sample.time = {123, 7};
  sample.position = Vec3{1.0f, 2.0f, 3.0f};
  h.receive(2, sample, kChannelPlayerSamples);
  h.receive(2, Chat{0, "hello"}, kChannelSession);
  h.receive(2, PlayerStatus{0, status::paused}, kChannelSession);

  CHECK(h.to(2).empty());  // never echoed to the sender
  for (ConnectionId id : {1u, 3u}) {
    auto msgs = h.to(id);
    REQUIRE(msgs.size() == 3);
    CHECK(msgs[0].channel == kChannelPlayerSamples);
    const auto* s = std::get_if<PlayerSample>(&msgs[0].message);
    REQUIRE(s != nullptr);
    CHECK(s->player_number == 2);
    CHECK(s->time == sample.time);
    CHECK(s->position == sample.position);
    CHECK(msgs[1].channel == kChannelSession);
    CHECK(std::get<Chat>(msgs[1].message) == Chat{2, "hello"});
    CHECK(std::get<PlayerStatus>(msgs[2].message) == PlayerStatus{2, status::paused});
  }
  CHECK(h.session.stats().relayed == 3);
}

TEST_CASE("row 341: the typing status bit is relayed as it came, with the others kept") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(2, PlayerStatus{0, static_cast<std::uint8_t>(status::typing | status::paused)}, kChannelSession);
  auto msgs = h.to(1);
  REQUIRE(msgs.size() == 1);
  CHECK(std::get<PlayerStatus>(msgs[0].message) ==
        PlayerStatus{2, static_cast<std::uint8_t>(status::typing | status::paused)});
  h.clear();
  h.receive(2, PlayerStatus{0, status::typing}, kChannelSession);  // typing alone: not paused, nothing else
  msgs = h.to(1);
  REQUIRE(msgs.size() == 1);
  CHECK(std::get<PlayerStatus>(msgs[0].message) == PlayerStatus{2, status::typing});
}

TEST_CASE("an emote goes to the other players with the sender's number, and a late joiner gets none") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();

  h.receive(2, Emote{0, 5}, kChannelSession);
  CHECK(h.to(2).empty());  // never echoed to the sender
  for (ConnectionId id : {1u, 3u}) {
    auto msgs = h.to(id);
    REQUIRE(msgs.size() == 1);
    CHECK(msgs[0].channel == kChannelSession);
    CHECK(std::get<Emote>(msgs[0].message) == Emote{2, 5});
  }

  // It is not kept: the fourth player's join brings no EMOTE.
  h.clear();
  h.join(4, "Sam");
  for (const auto& sent : h.sent) {
    CHECK(std::get_if<Emote>(&sent.message) == nullptr);
  }
}

TEST_CASE("KILL_OWED and its answer are relayed with the sender's number (fix-kill-credit-sent-once-0153)") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  KillOwed owed{0, 2, 7, 1, false, "Enemy_MiddleBoss_BigOcta"};
  h.receive(1, owed, kChannelSession);
  owed.player_number = 1;
  CHECK(only_message_to<KillOwed>(h, 2) == owed);
  h.clear();
  KillOwed answer{0, 1, 7, 1, true, "Enemy_MiddleBoss_BigOcta"};
  h.receive(2, answer, kChannelSession);
  answer.player_number = 2;
  CHECK(only_message_to<KillOwed>(h, 1) == answer);
}

TEST_CASE("TEST_PAYLOAD is relayed unchanged on channel 0 or 3") {
  Harness h;
  h.join(1, "a");
  h.join(2, "b");
  h.clear();
  TestPayload p{42, {9, 9, 9}};
  h.receive(1, p, kChannelSession);
  h.receive(1, p, kChannelPlayerSamples);
  auto msgs = h.to(2);
  REQUIRE(msgs.size() == 2);
  CHECK(msgs[0].channel == kChannelSession);
  CHECK(msgs[1].channel == kChannelPlayerSamples);
  CHECK(std::get<TestPayload>(msgs[1].message) == p);
}

TEST_CASE("a spoofed sender, a wrong channel or a server-only message is refused") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();

  h.receive(1, Chat{2, "I am Zelda"}, kChannelSession);  // claims a number
  h.receive(1, PlayerStatus{0, 0}, kChannelPlayerSamples);  // wrong channel
  h.receive(1, PlayerJoined{3, "ghost"}, kChannelSession);  // server only
  h.receive(1, PlayerLeft{2, LeaveReason::kicked}, kChannelSession);

  CHECK(h.sent.empty());
  const Stats& st = h.session.stats();
  CHECK(st.errors(Error::wrong_sender) == 3);
  CHECK(st.errors(Error::wrong_channel) == 1);
  CHECK(st.relayed == 0);
  CHECK(h.session.player_count() == 2);
}

TEST_CASE("garbage, unknown types and a second HELLO are dropped and counted") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();

  h.receive_raw(1, {}, kChannelSession);
  h.receive_raw(1, {0xff}, kChannelSession);
  h.receive_raw(1, {200, 0, 0, 0}, kChannelSession);  // unknown type 200
  h.receive(1, hello_from("Link again"), kChannelSession);

  CHECK(h.sent.empty());
  const Stats& st = h.session.stats();
  CHECK(st.errors(Error::truncated) == 2);
  CHECK(st.errors(Error::unknown_type) == 1);
  CHECK(st.repeated_hello == 1);
  CHECK(st.dropped() == 4);
}

TEST_CASE("nothing but HELLO is accepted before WELCOME") {
  Harness h;
  h.join(1, "Link");
  h.clear();
  h.connect(2);
  h.receive(2, Chat{0, "hi"}, kChannelSession);
  h.receive(2, Ping{5}, kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().before_welcome == 2);
}

TEST_CASE("PING is answered with PONG echoing its time") {
  Harness h;
  h.join(1, "Link");
  h.clear();
  h.now += 500;
  h.receive(1, Ping{777}, kChannelSession);
  const auto pong = only_message_to<Pong>(h, 1);
  REQUIRE(pong.has_value());
  CHECK(pong->ping_sender_time_us == 777);
  CHECK(pong->receiver_time_us == h.now);
}

TEST_CASE("the server pings each player every 250 ms") {
  Harness h;
  h.join(1, "Link");
  h.clear();
  h.now += 200'000;
  h.session.tick(h.now);
  h.collect();
  CHECK(h.sent.empty());
  h.now += 50'000;
  h.session.tick(h.now);
  h.collect();
  const auto ping = only_message_to<Ping>(h, 1);
  REQUIRE(ping.has_value());
  CHECK(ping->sender_time_us == h.now);
}

TEST_CASE("no HELLO within 10 seconds drops the connection") {
  Harness h;
  h.connect(1);
  h.now += 9'999'999;
  h.session.tick(h.now);
  h.collect();
  CHECK(h.dropped.empty());
  h.now += 1;
  h.session.tick(h.now);
  h.collect();
  CHECK(h.dropped == std::vector<ConnectionId>{1});
  CHECK(h.sent.empty());
}

TEST_CASE("a refused connection that keeps sending is still dropped after the grace time") {
  Harness h;
  h.connect(1);
  Hello wrong = hello_from("Link");
  wrong.protocol_version = kProtocolVersion + 1;
  h.receive(1, wrong, kChannelSession);
  REQUIRE(h.dropped == std::vector<ConnectionId>{1});
  h.clear();
  // The peer never lets the transport close it and keeps talking.
  for (int i = 0; i < 100; ++i) {
    h.now += 100'000;
    h.receive(1, Ping{h.now}, kChannelSession);
    h.session.tick(h.now);
    h.collect();
  }
  CHECK(h.dropped == std::vector<ConnectionId>{1});
  CHECK(h.sent.empty());
  CHECK(h.session.stats().after_refused == 100);
  // Gone from the session: what it sends now is not even counted.
  h.receive(1, Ping{h.now}, kChannelSession);
  CHECK(h.session.stats().after_refused == 100);
}

TEST_CASE("a player flooding reliable messages is held to the rate, after a burst") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  // 60 a second with bursts of 120: 200 at once lets 120 through; the other 80 wait (reliable: never dropped
  // under reliable_queue_max, row 164 follow-up). TEST_PAYLOAD on the session channel: a reliable message with no
  // rule of its own (CHAT has its own chat rate since protocol 26, kChatLines).
  for (int i = 0; i < 200; ++i) h.receive(1, TestPayload{static_cast<std::uint32_t>(i), {}}, kChannelSession);
  CHECK(h.to(2).size() == 120);
  CHECK(h.session.stats().rate_limited == 0);
  CHECK(h.session.stats().rate_deferred == 80);
  // Half a second later, 30 more: the waiting ones first, the new ones wait behind them.
  h.clear();
  h.now += 500'000;
  h.session.tick(h.now);
  for (int i = 0; i < 100; ++i) h.receive(1, TestPayload{static_cast<std::uint32_t>(i), {}}, kChannelSession);
  std::size_t relayed = 0;  // (the tick's own PING to player 2 is not one)
  for (const Sent& sent : h.to(2)) relayed += std::holds_alternative<TestPayload>(sent.message) ? 1 : 0;
  CHECK(relayed == 30);
  // PINGs share the budget, so a flood of them gets no flood of PONGs.
  h.clear();
  h.receive(1, Ping{1}, kChannelSession);
  CHECK(h.to(1).empty());
  // The other player and the unreliable channel are not affected.
  h.receive(2, Chat{0, "hi"}, kChannelSession);
  h.receive(1, TestPayload{1, {}}, kChannelPlayerSamples);
  CHECK(h.to(1).size() == 1);
  CHECK(h.to(2).size() == 1);
}

TEST_CASE("row 164 follow-up: reliable messages over the rate wait in order and none is lost, up to reliable_queue_max") {
  SessionConfig config;
  config.reliable_queue_max = 50;
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  // A burst of 120 goes at once, 50 wait, the rest past the queue are dropped and counted (TEST_PAYLOAD: a reliable
  // message with no rule of its own; CHAT has the chat rate).
  for (int i = 0; i < 200; ++i) h.receive(1, TestPayload{static_cast<std::uint32_t>(i), {}}, kChannelSession);
  CHECK(h.to(2).size() == 120);
  CHECK(h.session.stats().rate_deferred == 50);
  CHECK(h.session.stats().rate_limited == 30);
  // Over the next second the waiting ones go, in the order they came.
  h.clear();
  for (int i = 0; i < 10; ++i) {
    h.now += 100'000;
    h.session.tick(h.now);
  }
  h.collect();
  std::vector<std::uint32_t> order;
  for (const auto& sent : h.to(2)) {
    if (const auto* p = std::get_if<TestPayload>(&sent.message)) order.push_back(p->sequence);
  }
  REQUIRE(order.size() == 50);
  for (int i = 0; i < 50; ++i) CHECK(order[static_cast<std::size_t>(i)] == static_cast<std::uint32_t>(120 + i));
}

TEST_CASE("row 164 follow-up: the reliable messages that wait are bounded in bytes too (reliable_queue_bytes_max)") {
  SessionConfig config;
  config.reliable_queue_bytes_max = 10'000;
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  for (int i = 0; i < 120; ++i) h.receive(1, Chat{0, "x"}, kChannelSession);  // the burst
  const Chat big{0, std::string(kMaxChatChars, 'c')};
  const std::size_t size = bytes_of(big).size();
  const std::size_t fit = config.reliable_queue_bytes_max / size;
  REQUIRE(fit >= 1);
  for (std::size_t i = 0; i < fit + 3; ++i) h.receive(1, big, kChannelSession);
  CHECK(h.session.stats().rate_deferred == fit);
  CHECK(h.session.stats().rate_limited == 3);
  // Once the waiting ones went, the room is free again.
  for (int i = 0; i < 20; ++i) {
    h.now += 100'000;
    h.session.tick(h.now);
  }
  h.receive(1, big, kChannelSession);
  CHECK(h.session.stats().rate_limited == 3);
}

TEST_CASE("a player flooding samples is held to the unreliable rate") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  PlayerSample sample;
  sample.time = {1, 1};
  for (int i = 0; i < 2000; ++i) h.receive(1, sample, kChannelPlayerSamples);
  CHECK(h.to(2).size() == 1200);  // row 405: a burst of twice unreliable_per_second (600)
  // A player at the protocol's own rate, 60 samples a second, is never cut.
  h.clear();
  h.now += 10'000'000;
  for (int i = 0; i < 600; ++i) {
    h.now += 16'667;
    h.receive(1, sample, kChannelPlayerSamples);
  }
  CHECK(h.to(2).size() == 600);
}

TEST_CASE("a player silent for 10 seconds is dropped as timed out") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  // Player 1 keeps talking; player 2 goes quiet.
  for (int i = 0; i < 40; ++i) {
    h.now += 250'000;
    h.receive(1, Ping{h.now}, kChannelSession);
    h.session.tick(h.now);
    h.collect();
  }
  CHECK(h.dropped == std::vector<ConnectionId>{2});
  CHECK(h.session.player_count() == 1);
  bool told = false;
  for (const Sent& s : h.to(1)) {
    if (const auto* left = std::get_if<PlayerLeft>(&s.message)) {
      CHECK(*left == PlayerLeft{2, LeaveReason::timed_out});
      told = true;
    }
  }
  CHECK(told);
  // The transport reporting the same drop later changes nothing.
  h.clear();
  h.session.disconnected(2, h.now);
  h.collect();
  CHECK(h.sent.empty());
}

TEST_CASE("a transport drop after long silence is reported as timed out") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.now += 6'000'000;
  h.session.disconnected(2, h.now);
  h.collect();
  const auto left = only_message_to<PlayerLeft>(h, 1);
  REQUIRE(left.has_value());
  CHECK(left->reason == LeaveReason::timed_out);
}

TEST_CASE("an empty session forgets the game build the first player set") {
  Harness h;
  h.join(1, "Link");
  h.session.disconnected(1, h.now);
  h.collect();
  h.clear();
  h.connect(2);
  Hello other = hello_from("Zelda");
  other.game_build_id = "0000000000000000";
  h.receive(2, other, kChannelSession);
  auto msgs = h.to(2);
  REQUIRE(msgs.size() == 4);  // WELCOME, then HOST, DBNO_MODE and FLAG_SNAPSHOT
  CHECK(std::holds_alternative<Welcome>(msgs[0].message));
}

TEST_CASE("one address may hold only 4 connections without HELLO, one more is refused") {
  Harness h;
  constexpr std::uint32_t kHome = 0x0100007F;  // 127.0.0.1 as ENet keeps it
  constexpr std::uint32_t kAway = 0x0200000A;
  for (ConnectionId id = 1; id <= 4; ++id) CHECK(h.session.connected(id, h.now, kHome));
  CHECK(h.session.half_open_count(kHome) == 4);

  CHECK_FALSE(h.session.connected(5, h.now, kHome));
  CHECK_FALSE(h.session.connected(6, h.now, kHome));
  CHECK(h.session.stats().half_open_limited == 2);
  CHECK(h.session.half_open_count(kHome) == 4);
  // The refused ones get nothing and are not in the session: their packets
  // are the transport's mistake, a HELLO from them never welcomed.
  h.collect();
  CHECK(h.sent.empty());
  CHECK(h.dropped.empty());
  h.receive(5, hello_from("Ghost"), kChannelSession);
  CHECK(h.sent.empty());
  CHECK(!h.session.player_number(5).has_value());

  // Another address is not affected, nor a connection with no address.
  for (ConnectionId id = 10; id <= 13; ++id) CHECK(h.session.connected(id, h.now, kAway));
  CHECK(h.session.connected(20, h.now));
  CHECK(h.session.stats().half_open_limited == 2);
  CHECK(h.session.stats().dropped() == 0);  // connections, not packets
}

TEST_CASE("a HELLO, a refusal or a drop frees a half-open place") {
  Harness h;
  constexpr std::uint32_t kHome = 0x0100007F;
  for (ConnectionId id = 1; id <= 4; ++id) REQUIRE(h.session.connected(id, h.now, kHome));
  REQUIRE_FALSE(h.session.connected(5, h.now, kHome));

  h.receive(1, hello_from("Link"), kChannelSession);
  REQUIRE(h.session.player_number(1) == 1);
  CHECK(h.session.half_open_count(kHome) == 3);
  CHECK(h.session.connected(6, h.now, kHome));

  h.receive(2, hello_from("link"), kChannelSession);  // name taken: refused
  CHECK(h.session.half_open_count(kHome) == 3);
  CHECK(h.session.connected(7, h.now, kHome));

  h.session.disconnected(3, h.now);
  CHECK(h.session.connected(8, h.now, kHome));
  CHECK_FALSE(h.session.connected(9, h.now, kHome));
  CHECK(h.session.stats().half_open_limited == 2);
}

TEST_CASE("4 players from one address joining at the same moment are all let in") {
  Harness h;
  constexpr std::uint32_t kHome = 0x0100007F;
  for (ConnectionId id = 1; id <= 4; ++id) REQUIRE(h.session.connected(id, h.now, kHome));
  const char* names[] = {"Link", "Zelda", "Saria", "Darunia"};
  for (ConnectionId id = 1; id <= 4; ++id) {
    h.receive(id, hello_from(names[id - 1]), kChannelSession);
  }
  CHECK(h.session.player_count() == 4);
  // With all of them in, the address may again open 4 more (a fifth player
  // is then told the server is full, not cut silently).
  for (ConnectionId id = 5; id <= 8; ++id) CHECK(h.session.connected(id, h.now, kHome));
  CHECK(h.session.stats().half_open_limited == 0);
}

TEST_CASE("the half-open limit is a setting, and 0 turns it off") {
  SessionConfig two;
  two.max_half_open_per_address = 2;
  Harness h(two);
  CHECK(h.session.connected(1, h.now, 7u));
  CHECK(h.session.connected(2, h.now, 7u));
  CHECK_FALSE(h.session.connected(3, h.now, 7u));

  SessionConfig off;
  off.max_half_open_per_address = 0;
  Harness unlimited(off);
  for (ConnectionId id = 1; id <= 64; ++id) CHECK(unlimited.session.connected(id, unlimited.now, 7u));
  CHECK(unlimited.session.stats().half_open_limited == 0);
}

TEST_CASE("the HELLO timeout still drops half-open connections, freeing their places") {
  Harness h;
  constexpr std::uint32_t kHome = 0x0100007F;
  for (ConnectionId id = 1; id <= 4; ++id) REQUIRE(h.session.connected(id, h.now, kHome));
  h.now += 10'000'000;
  h.session.tick(h.now);
  h.collect();
  CHECK(h.dropped.size() == 4);
  CHECK(h.session.half_open_count(kHome) == 0);
  CHECK(h.session.connected(5, h.now, kHome));
}

// ---------------------------------------------------------------- stage 1 steps 3 and 4

namespace {

FlagEntry flag(std::uint32_t hash, std::uint32_t value, std::uint16_t index = 0) {
  return FlagEntry{hash, index, FlagKind::uint32, value};
}

FlagEntry key64(std::uint64_t key, std::uint32_t value) {
  return FlagEntry{FlagKey::key64_flag(key), FlagKind::boolean, value};
}

std::vector<FlagEntry> many(std::uint32_t first, std::size_t n) {
  std::vector<FlagEntry> out;
  for (std::size_t i = 0; i < n; ++i) out.push_back(flag(first + static_cast<std::uint32_t>(i), 1));
  return out;
}

template <typename T>
std::vector<T> messages_of(const Harness& h, ConnectionId id) {
  std::vector<T> out;
  for (const Sent& s : h.to(id)) {
    if (const auto* m = std::get_if<T>(&s.message)) out.push_back(*m);
  }
  return out;
}

}  // namespace

TEST_CASE("the first player hosts, each joiner is told who hosts, then sent the table") {
  Harness h;
  CHECK(h.session.host() == std::nullopt);
  h.join(1, "Link");
  CHECK(h.session.host() == std::optional<std::uint8_t>{1});
  auto msgs = h.to(1);
  REQUIRE(msgs.size() == 4);  // WELCOME, HOST, DBNO_MODE, FLAG_SNAPSHOT
  CHECK(std::holds_alternative<Welcome>(msgs[0].message));
  CHECK(msgs[1].channel == kChannelProgress);
  CHECK(std::get<Host>(msgs[1].message) == Host{1});
  CHECK(msgs[2].channel == kChannelSession);
  CHECK(std::holds_alternative<DbnoMode>(msgs[2].message));
  CHECK(msgs[3].channel == kChannelProgress);
  CHECK(std::get<FlagSnapshot>(msgs[3].message) == FlagSnapshot{0, 1, {}});

  h.clear();
  h.join(2, "Zelda");
  CHECK(h.session.host() == std::optional<std::uint8_t>{1});
  CHECK(messages_of<Host>(h, 2) == std::vector<Host>{Host{1}});
  CHECK(messages_of<FlagSnapshot>(h, 2).size() == 1);
  // The others are told of the joiner only.
  CHECK(only_message_to<PlayerJoined>(h, 1).has_value());
}

TEST_CASE("when the host leaves, the lowest remaining number hosts and everyone is told") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();

  h.session.disconnected(1, h.now);
  h.collect();
  CHECK(h.session.host() == std::optional<std::uint8_t>{2});
  for (ConnectionId id : {2u, 3u}) {
    auto msgs = h.to(id);
    REQUIRE(msgs.size() == 2);
    CHECK(std::holds_alternative<PlayerLeft>(msgs[0].message));
    CHECK(msgs[1].channel == kChannelProgress);
    CHECK(std::get<Host>(msgs[1].message) == Host{2});
  }

  // A newcomer takes the free number 1 but does not take over.
  h.clear();
  Welcome w = h.join(4, "Darunia");
  CHECK(w.player_number == 1);
  CHECK(h.session.host() == std::optional<std::uint8_t>{2});
  CHECK(messages_of<Host>(h, 4) == std::vector<Host>{Host{2}});

  // A player who is not the host leaving changes nothing.
  h.clear();
  h.session.disconnected(3, h.now);
  h.collect();
  CHECK(messages_of<Host>(h, 2).empty());
  CHECK(messages_of<Host>(h, 4).empty());

  // The host leaves again: now player 1 (connection 4) is the lowest.
  h.clear();
  h.session.disconnected(2, h.now);
  h.collect();
  CHECK(h.session.host() == std::optional<std::uint8_t>{1});
  CHECK(messages_of<Host>(h, 4) == std::vector<Host>{Host{1}});
}

TEST_CASE("join partner goes to the named player only, and the answer back") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();

  h.receive(1, JoinPartner{0, 3, 7, JoinKind::request, std::nullopt}, kChannelSession);
  CHECK(h.to(2).empty());
  CHECK(h.to(1).empty());
  auto ask = only_message_to<JoinPartner>(h, 3);
  REQUIRE(ask.has_value());
  CHECK(ask->player_number == 1);
  CHECK(ask->other_player == 3);
  CHECK(ask->request_id == 7);
  CHECK(ask->kind == JoinKind::request);
  CHECK(h.sent[0].channel == kChannelSession);

  h.clear();
  JoinTarget where{"spot00", {1.0f, 2.0f, 3.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
  h.receive(3, JoinPartner{0, 1, 7, JoinKind::accept, where}, kChannelSession);
  CHECK(h.to(2).empty());
  CHECK(h.to(3).empty());
  auto yes = only_message_to<JoinPartner>(h, 1);
  REQUIRE(yes.has_value());
  CHECK(*yes == JoinPartner{3, 1, 7, JoinKind::accept, where});

  h.clear();
  h.receive(2, JoinPartner{0, 1, 8, JoinKind::refuse, std::nullopt, JoinRefuseReason::busy},
            kChannelSession);
  auto no = only_message_to<JoinPartner>(h, 1);
  REQUIRE(no.has_value());
  CHECK(no->player_number == 2);
  CHECK(no->kind == JoinKind::refuse);
  CHECK(no->reason == JoinRefuseReason::busy);
  CHECK(h.session.stats().join_relayed == 3);
}

TEST_CASE("a join request for a player not there is refused by the server, with the same id") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();

  h.receive(1, JoinPartner{0, 4, 9, JoinKind::request, std::nullopt}, kChannelSession);
  CHECK(h.to(2).empty());
  auto no = only_message_to<JoinPartner>(h, 1);
  REQUIRE(no.has_value());
  CHECK(no->player_number == 4);
  CHECK(no->other_player == 1);
  CHECK(no->request_id == 9);
  CHECK(no->kind == JoinKind::refuse);
  CHECK(no->reason == JoinRefuseReason::not_there);
  CHECK(h.session.stats().join_not_there == 1);
  CHECK(h.session.stats().join_relayed == 0);

  // An answer to a player who has gone is dropped, not answered.
  h.clear();
  h.receive(2, JoinPartner{0, 3, 9, JoinKind::refuse, std::nullopt, JoinRefuseReason::declined},
            kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().join_dropped == 1);
}

TEST_CASE("a join partner naming its own sender is dropped") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(2, JoinPartner{0, 2, 1, JoinKind::request, std::nullopt}, kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().join_dropped == 1);
  CHECK(h.session.stats().dropped() >= 1);
}

TEST_CASE("flag set goes to the host only, the host's own back to itself") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();

  h.receive(2, FlagSet{0, {flag(5, 1)}}, kChannelProgress);
  // The set to the host; who asked (FLAG_ORIGIN) to the others but the host.
  REQUIRE(h.sent.size() == 2);
  CHECK(h.sent[0].to == 1);
  CHECK(h.sent[0].channel == kChannelProgress);
  CHECK(std::get<FlagSet>(h.sent[0].message) == FlagSet{2, {flag(5, 1)}});
  CHECK(h.sent[1].to == 3);
  CHECK(h.sent[1].channel == kChannelProgress);
  CHECK(std::get<FlagOrigin>(h.sent[1].message) == FlagOrigin{2, {flag(5, 1)}});
  // A FLAG_SET changes nothing on the server: only the host's answer does.
  CHECK(h.session.flag_count() == 0);

  h.clear();
  h.receive(1, FlagSet{0, {flag(6, 2)}}, kChannelProgress);
  REQUIRE(h.sent.size() == 3);
  CHECK(h.sent[0].to == 1);
  CHECK(std::get<FlagSet>(h.sent[0].message) == FlagSet{1, {flag(6, 2)}});
  CHECK(std::get<FlagOrigin>(h.sent[1].message) == FlagOrigin{1, {flag(6, 2)}});
  CHECK(std::get<FlagOrigin>(h.sent[2].message) == FlagOrigin{1, {flag(6, 2)}});
  CHECK(h.session.stats().flag_relayed == 2);
  CHECK(h.session.stats().origins_sent == 3);
}

TEST_CASE("flag state is taken from the host only, kept, and relayed to everyone else") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();

  h.receive(2, FlagState{0, {flag(5, 1)}}, kChannelProgress);
  h.receive(3, FlagSnapshot{0, 1, {flag(5, 1)}}, kChannelProgress);
  CHECK(h.sent.empty());
  CHECK(h.session.flag_count() == 0);
  CHECK(h.session.stats().flag_refused == 2);

  h.receive(1, FlagState{0, {flag(5, 1), flag(5, 3, 2)}}, kChannelProgress);
  CHECK(h.to(1).empty());
  for (ConnectionId id : {2u, 3u}) {
    auto st = only_message_to<FlagState>(h, id);
    REQUIRE(st.has_value());
    CHECK(*st == FlagState{1, {flag(5, 1), flag(5, 3, 2)}});
  }
  CHECK(h.session.flag_count() == 2);  // (hash, index) keys: index 2 is its own

  // A later value replaces the kept one.
  h.receive(1, FlagState{0, {flag(5, 0)}}, kChannelProgress);
  CHECK(h.session.flag_count() == 2);
  h.clear();
  h.join(4, "Darunia");
  auto snap = messages_of<FlagSnapshot>(h, 4);
  REQUIRE(snap.size() == 1);
  CHECK(snap[0].flags == std::vector<FlagEntry>{flag(5, 0), flag(5, 3, 2)});
}

TEST_CASE("a host's FLAG_RESET replaces the kept values, 0s included, and goes to everyone else") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, FlagState{0, {flag(5, 1), flag(6, 1)}}, kChannelProgress);
  h.clear();

  h.receive(2, FlagReset{0, {flag(5, 0)}}, kChannelProgress);  // not the host
  CHECK(h.sent.empty());

  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);  // the host loaded an older save
  CHECK(h.to(1).empty());
  auto r = only_message_to<FlagReset>(h, 2);
  REQUIRE(r.has_value());
  CHECK(*r == FlagReset{1, {flag(5, 0)}, 1});  // the server's first load number
  CHECK(h.session.stats().host_resets == 1);  // on_host_reset ran once
  h.clear();
  h.join(3, "Saria");
  auto snap = messages_of<FlagSnapshot>(h, 3);
  REQUIRE(snap.size() == 1);
  CHECK(snap[0].flags == std::vector<FlagEntry>{flag(5, 0), flag(6, 1)});
}

TEST_CASE("report 138 (4): a guest's old value in flight just after the host's save load is refused, its new ones go") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, FlagState{0, {flag(5, 16), flag(6, 1)}}, kChannelProgress);
  h.receive(1, FlagReset{0, {flag(5, 12), flag(6, 0)}}, kChannelProgress);  // the save: MaxLife 12, the boss alive
  h.clear();
  // Sent before player 2's game had the reset: its old 16 and its beaten boss. Refused; another flag goes on.
  h.receive(2, FlagSet{0, {flag(5, 16), flag(6, 1), flag(7, 1)}}, kChannelProgress);
  auto relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags == std::vector<FlagEntry>{flag(7, 1)});
  CHECK(h.session.stats().reset_fenced == 2);
  // The reset's own value, and a count change, are never refused.
  h.clear();
  h.receive(2, FlagSet{0, {flag(5, 12), FlagEntry{8, 0, FlagKind::count_delta, 1}}}, kChannelProgress);
  relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags.size() == 2);
  // design-reset-fence-seq-0144: once its game sends the load number back, its change is its own at once (a heart
  // container taken in the refight), no time later.
  h.clear();
  h.receive(2, FlagLoad{h.room(), 1}, kChannelProgress);
  CHECK(h.session.stats().load_acks == 1);
  h.receive(2, FlagSet{0, {flag(5, 16)}}, kChannelProgress);
  relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags == std::vector<FlagEntry>{flag(5, 16)});
  CHECK(h.session.stats().reset_fenced == 2);
}

// design-progress-loss-0152 phase 3: a count change is added once, whatever is lost on the way.
namespace {
FlagEntry count_total(std::uint32_t hash, std::int32_t n) {
  return FlagEntry{hash, 0, FlagKind::int32, static_cast<std::uint32_t>(n)};
}
FlagDelta count_change(std::uint64_t stream, std::uint32_t seq, std::int32_t by, std::uint32_t load = 0,
                       std::uint32_t hash = 8) {
  return FlagDelta{0, stream, seq, load, FlagEntry{hash, 0, FlagKind::count_delta, static_cast<std::uint32_t>(by)}};
}
}  // namespace

TEST_CASE("count changes: passed to the host once its table is in, its ack kept with the total and passed back") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  const FlagDelta d = count_change(0xaau, 4, 1);
  h.receive(2, d, kChannelProgress);
  CHECK(messages_of<FlagDelta>(h, 1).empty());  // the host's table is not in: its value would go over the change
  CHECK(h.session.stats().count_early == 1);
  h.receive(1, FlagSnapshot{0, 1, {count_total(8, 2)}}, kChannelProgress);
  h.clear();
  h.receive(2, d, kChannelProgress);
  FlagDelta relayed = d;
  relayed.player_number = 2;
  CHECK(messages_of<FlagDelta>(h, 1) == std::vector{relayed});
  CHECK(messages_of<FlagDelta>(h, 3).empty());
  CHECK(messages_of<FlagOrigin>(h, 3) == std::vector{FlagOrigin{2, {d.entry}}});
  // Sent again while the host's game holds it: passed on (the host knows it), the others not told twice.
  h.clear();
  h.receive(2, d, kChannelProgress);
  CHECK(messages_of<FlagDelta>(h, 1).size() == 1);
  CHECK(messages_of<FlagOrigin>(h, 3).empty());
  // Only the host may ack.
  h.receive(3, FlagDeltaAck{2, d.stream, d.seq, count_total(8, 9)}, kChannelProgress);
  CHECK(messages_of<FlagDeltaAck>(h, 2).empty());
  h.clear();
  h.receive(1, FlagDeltaAck{2, d.stream, d.seq, count_total(8, 3)}, kChannelProgress);
  CHECK(messages_of<FlagDeltaAck>(h, 2) == std::vector{FlagDeltaAck{2, d.stream, d.seq, count_total(8, 3)}});
  // The ack was lost: answered by the server with the total it has, never passed on again.
  h.clear();
  h.receive(2, d, kChannelProgress);
  CHECK(messages_of<FlagDelta>(h, 1).empty());
  CHECK(messages_of<FlagDeltaAck>(h, 2) == std::vector{FlagDeltaAck{2, d.stream, d.seq, count_total(8, 3)}});
  CHECK(h.session.stats().count_repeats == 1);
}

TEST_CASE("count changes: a host's own give-back is named to the others before the total: no find") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, FlagSnapshot{0, 1, {count_total(8, 1)}}, kChannelProgress);
  h.clear();
  FlagDelta d = count_change(0xaau, 4, 1);
  d.entry.kind = FlagKind::count_back;
  h.receive(1, d, kChannelProgress);
  CHECK(messages_of<FlagOrigin>(h, 2) == std::vector{FlagOrigin{1, {d.entry}}});
  CHECK(messages_of<FlagState>(h, 2) == std::vector{FlagState{1, {count_total(8, 2)}}});
}

TEST_CASE("count changes: a host gone before its ack: the new host gets the change, one gone after it does not") {
  for (const bool acked : {false, true}) {
    CAPTURE(acked);
    Harness h;
    h.join(1, "Link");
    h.join(2, "Zelda");
    h.join(3, "Saria");
    h.receive(1, FlagSnapshot{0, 1, {count_total(8, 2)}}, kChannelProgress);
    const FlagDelta d = count_change(0xaau, 1, 1);
    h.receive(3, d, kChannelProgress);
    // The ack without the FLAG_STATE after it: the host went between the two.
    if (acked) h.receive(1, FlagDeltaAck{3, d.stream, d.seq, count_total(8, 3)}, kChannelProgress);
    h.session.disconnected(1, h.now);
    h.clear();
    h.receive(3, d, kChannelProgress);  // at the HOST message: the new host's table is not in yet
    CHECK(messages_of<FlagDelta>(h, 2).empty());
    h.receive(2, FlagSnapshot{0, 1, {count_total(8, 2)}}, kChannelProgress);
    h.collect();
    CHECK(messages_of<FlagState>(h, 2).size() == (acked ? 1 : 0));  // the 3 it did not hear of
    h.receive(3, d, kChannelProgress);
    CHECK(messages_of<FlagDelta>(h, 2).size() == (acked ? 0 : 1));
    CHECK(messages_of<FlagDeltaAck>(h, 3).size() == (acked ? 2 : 0));
  }
}

// rehost-newer-save onto progress-loss: one step at a host's leave does both.
TEST_CASE("the host leaves: the next host's table counts as not in yet, and the saves offered to the old host are over") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.receive(1, FlagSnapshot{0, 1, {count_total(8, 2)}}, kChannelProgress);
  h.receive(3, SaveOffer{0, 5, 0xabcdefu, 60, 1000, 0x77, 1, false}, kChannelSession);
  REQUIRE(h.session.stats().save_offers == 1);
  h.clear();
  h.receive(3, count_change(0xaau, 1, 1), kChannelProgress);
  REQUIRE(messages_of<FlagDelta>(h, 1).size() == 1);  // (the first host's table is in)
  h.session.disconnected(1, h.now);
  h.clear();
  const auto early = h.session.stats().count_early;
  h.receive(3, count_change(0xaau, 1, 1), kChannelProgress);
  CHECK(messages_of<FlagDelta>(h, 2).empty());  // set_host: player 2's table is not in
  CHECK(h.session.stats().count_early == early + 1);
  h.receive(2, SaveOfferAnswer{3, 5, SaveAnswer::take}, kChannelSession);  // offered to the host who left
  CHECK(messages_of<SaveOfferAnswer>(h, 3).empty());
  h.receive(3, SaveOffer{0, 5, 0xabcdefu, 60, 1000, 0x77, 1, false}, kChannelSession);  // to the new one
  CHECK(messages_of<SaveOffer>(h, 2).size() == 1);
  h.receive(2, FlagSnapshot{0, 1, {count_total(8, 2)}}, kChannelProgress);
  h.receive(3, count_change(0xaau, 1, 1), kChannelProgress);
  CHECK(messages_of<FlagDelta>(h, 2).size() == 1);
}

TEST_CASE("count changes: made before a host save load that set the count: settled with the save's count") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, FlagSnapshot{0, 1, {count_total(8, 2), count_total(9, 1)}}, kChannelProgress);
  h.receive(1, FlagReset{0, {count_total(8, 0)}}, kChannelProgress);
  h.clear();
  h.receive(2, count_change(0xaau, 1, 1, 0), kChannelProgress);
  CHECK(messages_of<FlagDelta>(h, 1).empty());
  CHECK(messages_of<FlagDeltaAck>(h, 2) == std::vector{FlagDeltaAck{2, 0xaau, 1, count_total(8, 0)}});
  CHECK(h.session.stats().count_fenced == 1);
  // Another count, and one made after the load; each says how many of the host's resets the server had.
  h.receive(2, count_change(0xaau, 2, 1, 0, 9), kChannelProgress);
  h.receive(2, count_change(0xaau, 3, 1, 1), kChannelProgress);
  const auto relayed = messages_of<FlagDelta>(h, 1);
  REQUIRE(relayed.size() == 2);
  CHECK(relayed[0].load == 1);
  CHECK(relayed[1].seq == 3);
}

TEST_CASE("count changes: a player that becomes host: the server adds what no host acked to its own value, once") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.receive(1, FlagSnapshot{0, 1, {count_total(8, 2)}}, kChannelProgress);
  h.session.disconnected(1, h.now);
  h.clear();
  // Its changes come before its table (its client sends what it owes first): added to the server's value at once.
  h.receive(2, count_change(0xaau, 1, 1), kChannelProgress);
  CHECK(h.session.stats().count_early == 0);
  CHECK(messages_of<FlagDeltaAck>(h, 2) == std::vector{FlagDeltaAck{2, 0xaau, 1, count_total(8, 3)}});
  CHECK(messages_of<FlagState>(h, 3) == std::vector{FlagState{2, {count_total(8, 3)}}});
  h.receive(2, count_change(0xaau, 1, 1), kChannelProgress);  // again
  CHECK(messages_of<FlagDeltaAck>(h, 2).back().entry == count_total(8, 3));
  // A count the server has no value for: settled, not added. The host's table brings it, the change in it.
  h.receive(2, count_change(0xaau, 2, 1, 0, 9), kChannelProgress);
  CHECK(messages_of<FlagDeltaAck>(h, 2).back().entry == FlagEntry{9, 0, FlagKind::count_delta, 0});
  h.clear();
  h.receive(2, FlagSnapshot{0, 1, {count_total(8, 3), count_total(9, 1)}}, kChannelProgress);  // its game has both
  h.collect();
  CHECK(messages_of<FlagState>(h, 2).empty());  // no clash: the server's 3 is the table's
  CHECK(messages_of<FlagState>(h, 3) == std::vector{FlagState{2, {count_total(9, 1)}}});
  h.receive(2, count_change(0xaau, 2, 1, 0, 9), kChannelProgress);  // that one again: still not added
  CHECK(messages_of<FlagDeltaAck>(h, 2).back().entry == count_total(9, 1));
  // fix-progress-loss-count-drops-0152: the host's own change in play (it hosts, its table is in) is added the same
  // way, once, and everyone else is told the total: a total alone was lost with the host's connection.
  h.clear();
  h.receive(2, count_change(0xaau, 3, -1, 0, 9), kChannelProgress);
  CHECK(messages_of<FlagDeltaAck>(h, 2) == std::vector{FlagDeltaAck{2, 0xaau, 3, count_total(9, 0)}});
  CHECK(messages_of<FlagState>(h, 3) == std::vector{FlagState{2, {count_total(9, 0)}}});
  h.receive(2, count_change(0xaau, 3, -1, 0, 9), kChannelProgress);  // its ack was lost in a drop
  CHECK(messages_of<FlagDeltaAck>(h, 2).back().entry == count_total(9, 0));
  CHECK(messages_of<FlagState>(h, 3).size() == 1);
}

// fix-owed-counts-next-group-0152: the room is kept over an emptied session for the same playthrough only.
namespace {
constexpr const char* kGameA = "00112233445566aa";
constexpr const char* kGameC = "00112233445566cc";
ModSettings plays(const std::string& game) {
  return ModSettings{0, {{"coop", "gold_skulltula", "shared"}, {"coop", "game", game}}};
}
std::vector<FlagLoad> loads_of(const Harness& h, ConnectionId id) {
  std::vector<FlagLoad> out;
  for (const auto& l : h.loads) {
    if (l.to == id) out.push_back(l.load);
  }
  return out;
}
// A game's client: a change goes out only in the room it was made in (Client::on_room).
bool owed_goes(const Harness& h, ConnectionId id, std::uint32_t room) {
  const auto told = loads_of(h, id);
  return !told.empty() && told.back().room == room;
}
// Player 1 hosts kGameA, player 2 is in, a save load was made; then everyone is gone.
void first_group(Harness& h) {
  h.join(1, "Link");
  h.receive(1, plays(kGameA), kChannelSession);
  h.join(2, "Zelda");
  h.receive(1, FlagSnapshot{0, 1, {count_total(8, 2), flag(5, 1)}}, kChannelProgress);
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
  h.receive(2, FlagLoad{h.room(), 1}, kChannelProgress);
  h.session.disconnected(2, h.now);
  h.session.disconnected(1, h.now);
  h.collect();
  REQUIRE(h.session.player_count() == 0);
}
}  // namespace

TEST_CASE("owed counts: the next group on the server, another save hosted: a new room, nothing of the last one's") {
  for (const bool guest_first : {false, true}) {  // the guest is back before the host's settings are in, or after
    CAPTURE(guest_first);
    Harness h;
    first_group(h);
    const std::uint32_t old = h.room();
    h.join(11, "Saria");
    if (guest_first) {
      h.join(12, "Zelda");
      CHECK(loads_of(h, 12).empty());  // not told a room that may be the last group's
    }
    h.receive(11, plays(kGameC), kChannelSession);
    if (!guest_first) h.join(12, "Zelda");
    h.receive(11, FlagSnapshot{0, 1, {count_total(8, 5), flag(5, 0)}}, kChannelProgress);
    REQUIRE(loads_of(h, 12).size() == 1);
    CHECK_FALSE(owed_goes(h, 12, old));
    CHECK(loads_of(h, 12).back().load == 0);
    CHECK(loads_of(h, 11).back() == loads_of(h, 12).back());  // the host is in the same room
    // Not fenced by the last group's save load, and its numbers start again.
    h.clear();
    h.receive(12, FlagSet{0, {flag(5, 1)}}, kChannelProgress);
    CHECK(messages_of<FlagSet>(h, 11).size() == 1);
    CHECK(h.session.stats().reset_fenced == 0);
    h.receive(12, count_change(0xbbu, 1, 1), kChannelProgress);
    CHECK(messages_of<FlagDelta>(h, 11).size() == 1);
  }
}

// fix-new-room-departed-acked-0152: the last room's load number, said while the room still waited, is no load of the
// new room: a player dropped with it is given the host load it missed.
TEST_CASE("owed counts: a new room forgets the load numbers of the last one for dropped players too") {
  // Zelda drops before the host names its game, or is back in by then (still waiting) and drops after it.
  for (const bool back_before : {false, true}) {
    CAPTURE(back_before);
    Harness h;
    first_group(h);
    const std::uint32_t old = h.room();
    const auto rejoin = [&](ConnectionId id, ConnectionId last) {
      const RejoinTokenBytes token = h.tokens.at(last);
      h.clear();
      h.connect(id);
      h.receive(id, RejoinClaim{token}, kChannelSession);
      h.receive(id, hello_from("Zelda"), kChannelSession);
    };
    h.join(11, "Saria");
    h.join(12, "Zelda");
    h.receive(12, FlagLoad{old, 1}, kChannelProgress);  // its game has that load of the last group's
    REQUIRE(h.session.stats().load_ack_refused == 0);
    h.session.disconnected(12, h.now, {}, true);  // lost, not left: its place is kept
    ConnectionId last = 12;
    if (back_before) {
      rejoin(13, last);
      last = 13;
    }
    h.receive(11, plays(kGameC), kChannelSession);
    const std::uint32_t room = loads_of(h, 11).back().room;
    REQUIRE(room != old);
    h.receive(11, FlagSnapshot{0, 1, {count_total(8, 5), flag(5, 1)}}, kChannelProgress);
    if (back_before) h.session.disconnected(last, h.now, {}, true);
    h.receive(11, FlagReset{0, {flag(5, 0)}}, kChannelProgress);  // load 1 of the new room, Zelda away
    rejoin(14, last);
    REQUIRE(loads_of(h, 14).size() == 1);
    CHECK(loads_of(h, 14).back().room == room);
    CHECK(loads_of(h, 14).back().load == 1);
    const auto resets = messages_of<FlagReset>(h, 14);
    REQUIRE(resets.size() == 1);
    CHECK(std::find(resets[0].flags.begin(), resets[0].flags.end(), flag(5, 0)) != resets[0].flags.end());
    CHECK(h.session.stats().rejoin_load_resyncs == 1);
  }
}

TEST_CASE("owed counts: the same playthrough, everyone dropped: the room is kept, whoever hosts and in any order") {
  for (const bool guest_hosts : {false, true}) {
    CAPTURE(guest_hosts);
    Harness h;
    first_group(h);
    const std::uint32_t old = h.room();
    const ConnectionId host = guest_hosts ? 12 : 11;
    const ConnectionId other = guest_hosts ? 11 : 12;
    h.join(host, guest_hosts ? "Zelda" : "Link");
    REQUIRE(loads_of(h, host).size() == 1);
    CHECK(owed_goes(h, host, old));
    CHECK(loads_of(h, host).back().load == 1);
    h.join(other, guest_hosts ? "Link" : "Zelda");
    // A game that was a guest names the id its old host told it (CoopGoldMode::OnHosting, a rejoin keeps it).
    h.receive(host, plays(kGameA), kChannelSession);
    h.receive(host, FlagSnapshot{0, 1, {count_total(8, 2)}}, kChannelProgress);
    REQUIRE(loads_of(h, other).size() == 1);
    CHECK(owed_goes(h, other, old));
    h.clear();
    const FlagDelta d = count_change(0xaau, 1, 1, 1);
    h.receive(other, d, kChannelProgress);
    CHECK(messages_of<FlagDelta>(h, host).size() == 1);
    const std::uint8_t number = messages_of<FlagDelta>(h, host).at(0).player_number;
    h.receive(host, FlagDeltaAck{number, d.stream, d.seq, count_total(8, 3)}, kChannelProgress);
    h.clear();
    h.receive(other, d, kChannelProgress);  // its ack was lost: once only
    CHECK(messages_of<FlagDelta>(h, host).empty());
    // Everyone gone again and back: still settled.
    h.session.disconnected(11, h.now);
    h.session.disconnected(12, h.now);
    h.join(21, "Link");
    h.receive(21, plays(kGameA), kChannelSession);
    h.join(22, "Zelda");
    h.receive(21, FlagSnapshot{0, 1, {count_total(8, 3)}}, kChannelProgress);
    h.clear();
    h.receive(22, d, kChannelProgress);
    CHECK(messages_of<FlagDelta>(h, 21).empty());
    CHECK(messages_of<FlagDeltaAck>(h, 22).size() == 1);
  }
}

TEST_CASE("owed counts: a host that names no game keeps the room, one that never does holds a guest 5 s at most") {
  Harness h;
  first_group(h);
  const std::uint32_t old = h.room();
  SUBCASE("settings with no id") {
    h.join(11, "Link");
    h.join(12, "Zelda");
    h.receive(11, ModSettings{0, {{"coop", "gold_skulltula", "shared"}}}, kChannelSession);
    CHECK(owed_goes(h, 12, old));
  }
  SUBCASE("no settings") {
    h.join(11, "Link");
    h.join(12, "Zelda");
    h.now += 4'900'000;
    h.session.tick(h.now);
    h.collect();
    CHECK(loads_of(h, 12).empty());
    h.now += 100'000;
    h.session.tick(h.now);
    h.collect();
    CHECK(owed_goes(h, 12, old));
  }
  SUBCASE("the host leaves first: the waiting guest hosts, has its room and names the game") {
    h.join(11, "Saria");
    h.join(12, "Zelda");
    h.join(13, "Link");
    h.session.disconnected(11, h.now);
    h.collect();
    CHECK(owed_goes(h, 12, old));
    CHECK(loads_of(h, 13).empty());
    h.receive(12, plays(kGameA), kChannelSession);
    CHECK(owed_goes(h, 13, old));
    CHECK(loads_of(h, 12).size() == 1);
  }
}

TEST_CASE("owed counts: the host's id changing in a session (another save loaded) is no new room") {
  Harness h;
  h.join(1, "Link");
  h.receive(1, plays(kGameA), kChannelSession);
  h.join(2, "Zelda");
  const std::uint32_t old = h.room();
  h.receive(1, plays(kGameC), kChannelSession);
  h.join(3, "Saria");
  CHECK(owed_goes(h, 3, old));
  CHECK(loads_of(h, 2).size() == 1);
  // The last id named is the session's.
  for (ConnectionId id : {1, 2, 3}) h.session.disconnected(id, h.now);
  h.join(4, "Link");
  h.receive(4, plays(kGameC), kChannelSession);
  h.join(5, "Zelda");
  CHECK(owed_goes(h, 5, old));
}

TEST_CASE("report 138 (4): the host's own changes are never fenced, a guest's that waited over its rate are") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, FlagState{0, {flag(5, 16), flag(6, 1)}}, kChannelProgress);
  h.clear();
  // Player 2 is over its rate: its FLAG_SET (its old values) waits behind the burst, then the host loads its save.
  for (int i = 0; i < 120; ++i) h.receive(2, Chat{0, "x"}, kChannelSession);
  h.receive(2, FlagSet{0, {flag(5, 16), flag(6, 1), flag(7, 1)}}, kChannelProgress);
  CHECK(h.session.stats().rate_deferred == 1);
  h.now += 100'000;
  h.receive(1, FlagReset{0, {flag(5, 12), flag(6, 0)}}, kChannelProgress);
  h.clear();
  // Handled after the reset, but it came before it: its old values are refused, the rest goes on.
  h.now += 100'000;
  h.session.tick(h.now);
  h.collect();
  auto relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags == std::vector<FlagEntry>{flag(7, 1)});
  CHECK(h.session.stats().reset_fenced == 2);
  // The host's own game goes on from its load at once: its change to a flag the reset set is its game's, kept.
  h.clear();
  h.receive(1, FlagSet{0, {flag(6, 1)}}, kChannelProgress);
  relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags == std::vector<FlagEntry>{flag(6, 1)});
  CHECK(h.session.stats().reset_fenced == 2);
}

TEST_CASE("a guest's fenced change is answered with the group's value, to that guest only") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.receive(1, FlagState{0, {flag(5, 16), flag(6, 1), flag(9, 1)}}, kChannelProgress);
  h.receive(1, FlagReset{0, {flag(5, 12), flag(6, 0), flag(9, 0)}}, kChannelProgress);
  // A host answer after the reset changed flag 9 again: the answer is the table's value, not the reset's.
  h.receive(1, FlagState{0, {flag(9, 2)}}, kChannelProgress);
  h.clear();
  h.receive(2, FlagSet{0, {flag(5, 16), flag(6, 1), flag(9, 1), flag(7, 1),
                           FlagEntry{8, 0, FlagKind::count_delta, 1}}},
            kChannelProgress);
  // The host gets the rest; the count delta passes.
  auto relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags == std::vector<FlagEntry>{flag(7, 1), FlagEntry{8, 0, FlagKind::count_delta, 1}});
  // The sender gets the group's value for each refused entry, as the host's FLAG_STATE.
  auto answer = only_message_to<FlagState>(h, 2);
  REQUIRE(answer.has_value());
  CHECK(*answer == FlagState{1, {flag(5, 12), flag(6, 0), flag(9, 2)}});
  CHECK(h.session.stats().reset_fenced == 3);
  CHECK(h.session.stats().reset_fence_answered == 3);
  // No one else hears of the refused entries.
  CHECK(messages_of<FlagState>(h, 3).empty());
  // A FLAG_SET whose entries are all refused is still answered, and nothing goes to the host.
  h.clear();
  h.receive(2, FlagSet{0, {flag(6, 1)}}, kChannelProgress);
  CHECK(messages_of<FlagSet>(h, 1).empty());
  answer = only_message_to<FlagState>(h, 2);
  REQUIRE(answer.has_value());
  CHECK(*answer == FlagState{1, {flag(6, 0)}});
  // The host's own game is never fenced nor answered.
  h.clear();
  h.receive(1, FlagSet{0, {flag(6, 1)}}, kChannelProgress);
  CHECK(messages_of<FlagState>(h, 1).empty());
  CHECK(h.session.stats().reset_fence_answered == 4);
  // After its ack a change its game makes again goes through.
  h.clear();
  h.receive(2, FlagLoad{h.room(), 1}, kChannelProgress);
  h.receive(2, FlagSet{0, {flag(6, 1)}}, kChannelProgress);
  CHECK(messages_of<FlagState>(h, 2).empty());
  relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags == std::vector<FlagEntry>{flag(6, 1)});
}

TEST_CASE("design-reset-fence-seq-0144: a guest's change right after its ack goes through, the same key's old one not") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  // Each joiner is told the room and the load number it starts at, before its snapshot.
  REQUIRE(h.loads.size() == 2);
  CHECK(h.loads[0].load.load == 0);
  CHECK(h.loads[1].to == 2);
  CHECK(h.loads[1].load.room == h.room());
  CHECK(h.room() != 0);
  h.receive(1, FlagState{0, {flag(5, 1)}}, kChannelProgress);  // the chest open
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);  // the host loads a save: closed again
  h.clear();
  // Made before player 2's game had the load: refused, answered.
  h.receive(2, FlagSet{0, {flag(5, 1)}}, kChannelProgress);
  CHECK(messages_of<FlagSet>(h, 1).empty());
  CHECK(only_message_to<FlagState>(h, 2) == FlagState{1, {flag(5, 0)}});
  // Its game applied the load (the ack), then opened the chest again in the same frame: 0 ms later, kept.
  h.clear();
  h.receive(2, FlagLoad{h.room(), 1}, kChannelProgress);
  h.receive(2, FlagSet{0, {flag(5, 1)}}, kChannelProgress);
  auto relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags == std::vector<FlagEntry>{flag(5, 1)});
  CHECK(messages_of<FlagState>(h, 2).empty());
  CHECK(h.session.stats().reset_fenced == 1);
  CHECK(h.session.stats().reset_fence_timed_out == 0);
}

TEST_CASE("design-reset-fence-seq-0144: with no ack a guest is fenced for reset_fence_us, then let through and counted") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
  h.clear();
  h.now += SessionConfig{}.reset_fence_us - 1;
  h.receive(2, FlagSet{0, {flag(5, 1)}}, kChannelProgress);
  CHECK(messages_of<FlagSet>(h, 1).empty());
  CHECK(h.session.stats().reset_fenced == 1);
  h.clear();
  h.now += 1;
  h.receive(2, FlagSet{0, {flag(5, 1)}}, kChannelProgress);
  auto relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags == std::vector<FlagEntry>{flag(5, 1)});
  CHECK(h.session.stats().reset_fenced == 1);
  CHECK(h.session.stats().reset_fence_timed_out == 1);
}

TEST_CASE("design-reset-fence-seq-0144: an ack waiting behind a rate-deferred old FLAG_SET leaves that one refused") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, FlagState{0, {flag(5, 1)}}, kChannelProgress);
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
  h.clear();
  // Player 2 is over its rate: its old FLAG_SET waits, its ack and its new FLAG_SET wait behind it, in order.
  for (int i = 0; i < 120; ++i) h.receive(2, Chat{0, "x"}, kChannelSession);
  h.receive(2, FlagSet{0, {flag(5, 1)}}, kChannelProgress);   // made before the load
  h.receive(2, FlagLoad{h.room(), 1}, kChannelProgress);
  h.receive(2, FlagSet{0, {flag(5, 1), flag(7, 1)}}, kChannelProgress);  // made after it
  CHECK(h.session.stats().rate_deferred == 3);
  h.clear();
  h.run(2'000'000);
  const auto relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags == std::vector<FlagEntry>{flag(5, 1), flag(7, 1)});
  CHECK(h.session.stats().reset_fenced == 1);
  CHECK(h.session.stats().load_acks == 1);
}

TEST_CASE("design-reset-fence-seq-0144: each FLAG_RESET part its own number, an ack of the first frees only its keys") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, FlagReset{0, {flag(5, 0), flag(6, 0)}}, kChannelProgress);
  h.receive(1, FlagReset{0, {flag(6, 0), flag(8, 0)}}, kChannelProgress);
  auto resets = messages_of<FlagReset>(h, 2);
  REQUIRE(resets.size() == 2);
  CHECK(resets[0].load == 1);
  CHECK(resets[1].load == 2);
  h.clear();
  h.receive(2, FlagLoad{h.room(), 1}, kChannelProgress);
  h.receive(2, FlagSet{0, {flag(5, 1), flag(6, 1), flag(8, 1)}}, kChannelProgress);
  // 5 only the first set: through. 6 the second set last, 8 only the second: refused.
  auto relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags == std::vector<FlagEntry>{flag(5, 1)});
  CHECK(only_message_to<FlagState>(h, 2) == FlagState{1, {flag(6, 0), flag(8, 0)}});
  h.clear();
  h.receive(2, FlagLoad{h.room(), 2}, kChannelProgress);
  h.receive(2, FlagLoad{h.room(), 1}, kChannelProgress);  // an older number never lowers the ack
  h.receive(2, FlagSet{0, {flag(6, 1), flag(8, 1)}}, kChannelProgress);
  relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags.size() == 2);
}

TEST_CASE("design-reset-fence-seq-0144: a joiner after the load is fenced until its ack, bad acks and a host's own number refused") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
  h.clear();
  h.join(3, "Saria");
  // Its FLAG_LOAD (room, 1) came before its snapshot.
  REQUIRE(h.loads.size() == 3);
  CHECK(h.loads[2].to == 3);
  CHECK(h.loads[2].load == FlagLoad{h.room(), 1});
  const auto snap_at = [&] {
    for (std::size_t i = 0; i < h.sent.size(); ++i) {
      if (h.sent[i].to == 3 && std::holds_alternative<FlagSnapshot>(h.sent[i].message)) return i;
    }
    return h.sent.size();
  }();
  CHECK(h.loads[2].at <= snap_at);
  CHECK(snap_at < h.sent.size());
  // Phase 2: it starts at 0, not at the join number: a change of its game before its snapshot is in is refused and
  // answered with the group's value; its ack after the snapshot frees it.
  h.clear();
  h.receive(3, FlagSet{0, {flag(5, 1)}}, kChannelProgress);
  CHECK(messages_of<FlagSet>(h, 1).empty());
  CHECK(messages_of<FlagState>(h, 3) == std::vector<FlagState>{FlagState{1, {flag(5, 0)}}});
  h.clear();
  h.receive(3, FlagLoad{h.room(), 1}, kChannelProgress);
  h.receive(3, FlagSet{0, {flag(5, 1)}}, kChannelProgress);
  CHECK(messages_of<FlagSet>(h, 1).size() == 1);
  // Player 2: an ack from another room, or of a number never given, is refused and changes nothing.
  h.clear();
  h.receive(2, FlagLoad{h.room() + 1, 1}, kChannelProgress);
  h.receive(2, FlagLoad{h.room(), 2}, kChannelProgress);
  CHECK(h.session.stats().load_ack_refused == 2);
  CHECK(h.session.stats().load_acks == 1);  // player 3's, above
  h.receive(2, FlagSet{0, {flag(5, 1)}}, kChannelProgress);
  CHECK(messages_of<FlagSet>(h, 1).empty());
  // A host's FLAG_RESET with a load number of its own is refused: the server gives the numbers.
  h.clear();
  const auto resets_before = h.session.stats().host_resets;
  h.receive(1, FlagReset{0, {flag(5, 1)}, 9}, kChannelProgress);
  CHECK(h.session.stats().host_resets == resets_before);
  CHECK(messages_of<FlagReset>(h, 2).empty());
}

// design-reset-fence-seq-0144 phase 2: the same number over a reconnect.
TEST_CASE("design-reset-fence-seq-0144 p2: a change resent after a reconnect is refused on a key loaded while away") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, FlagState{0, {flag(5, 1), flag(6, 1), flag(7, 0)}}, kChannelProgress);
  h.receive(1, FlagReset{0, {flag(6, 0)}}, kChannelProgress);  // load 1, while Zelda is in
  h.receive(2, FlagLoad{h.room(), 1}, kChannelProgress);       // her game has it
  // Her change to 5 and 6 is never answered: her connection drops, and the host loads a save meanwhile (load 2: 5 to 0).
  h.session.disconnected(2, h.now);
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
  h.clear();
  h.join(9, "Zelda");
  CHECK(h.session.stats().reset_fenced == 0);
  // Her watcher claims the number it had (1), then resends 5, 6 and 7 from the game as it was.
  h.receive(9, FlagLoad{h.room(), 1}, kChannelProgress);
  h.receive(9, FlagSet{0, {flag(5, 1), flag(6, 1), flag(7, 1)}}, kChannelProgress);
  // 5 (set by load 2, which her game never had) is refused and answered; 6 (load 1, acked) and 7 (no load) go on.
  auto relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags == std::vector<FlagEntry>{flag(6, 1), flag(7, 1)});
  CHECK(messages_of<FlagState>(h, 9) == std::vector<FlagState>{FlagState{1, {flag(5, 0)}}});
  CHECK(h.session.stats().reset_fenced == 1);
  CHECK(h.session.stats().reset_fence_answered == 1);
  // Her ack after the snapshot (the join number, 2): from here her change is her own.
  h.clear();
  h.receive(9, FlagLoad{h.room(), 2}, kChannelProgress);
  h.receive(9, FlagSet{0, {flag(5, 1)}}, kChannelProgress);
  relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags == std::vector<FlagEntry>{flag(5, 1)});
}

TEST_CASE("design-reset-fence-seq-0144 p2: a claim from another room counts for nothing, a joiner's count changes pass") {
  Harness h;
  h.join(1, "Link");
  h.receive(1, FlagState{0, {flag(5, 1)}}, kChannelProgress);
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
  h.join(2, "Zelda");
  h.clear();
  h.receive(2, FlagLoad{h.room() + 1, 1}, kChannelProgress);  // a game of a server started again
  CHECK(h.session.stats().load_ack_refused == 1);
  CHECK(h.session.stats().load_acks == 0);
  h.receive(2, FlagSet{0, {flag(5, 1), FlagEntry{8, 0, FlagKind::count_delta, 1}}}, kChannelProgress);
  auto relayed = messages_of<FlagSet>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].flags == std::vector<FlagEntry>{FlagEntry{8, 0, FlagKind::count_delta, 1}});
  CHECK(h.session.stats().reset_fenced == 1);
}

TEST_CASE("design-reset-fence-seq-0144 p2: a joiner's wait for its ack is bounded from its join, not from the load") {
  Harness h;
  h.join(1, "Link");
  h.receive(1, FlagState{0, {flag(5, 1)}}, kChannelProgress);
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
  h.now += 2 * SessionConfig{}.reset_fence_us;  // long after the load
  h.join(2, "Zelda");
  h.clear();
  h.receive(2, FlagSet{0, {flag(5, 1)}}, kChannelProgress);  // before its snapshot is in: still refused
  CHECK(messages_of<FlagSet>(h, 1).empty());
  CHECK(h.session.stats().reset_fenced == 1);
  h.clear();
  h.now += SessionConfig{}.reset_fence_us;  // no ack within the bound from its join: through, counted
  h.receive(2, FlagSet{0, {flag(5, 1)}}, kChannelProgress);
  CHECK(messages_of<FlagSet>(h, 1).size() == 1);
  CHECK(h.session.stats().reset_fence_timed_out == 1);
}

TEST_CASE("a joiner gets the table before any flag state sent after it joined") {
  Harness h;
  h.join(1, "Link");
  h.receive(1, FlagState{0, {flag(1, 1)}}, kChannelProgress);
  h.clear();

  h.join(2, "Zelda");
  h.receive(1, FlagState{0, {flag(2, 1)}}, kChannelProgress);
  auto msgs = h.to(2);
  REQUIRE(msgs.size() == 5);  // WELCOME, HOST, DBNO_MODE, FLAG_SNAPSHOT, FLAG_STATE
  CHECK(std::holds_alternative<Welcome>(msgs[0].message));
  CHECK(std::get<Host>(msgs[1].message) == Host{1});
  CHECK(std::holds_alternative<DbnoMode>(msgs[2].message));
  CHECK(std::get<FlagSnapshot>(msgs[3].message) == FlagSnapshot{0, 1, {flag(1, 1)}});
  CHECK(std::get<FlagState>(msgs[4].message) == FlagState{1, {flag(2, 1)}});
  CHECK(msgs[1].channel == kChannelProgress);
  for (std::size_t i = 3; i < 5; ++i) CHECK(msgs[i].channel == kChannelProgress);
}

TEST_CASE("a large table goes to a joiner in parts") {
  Harness h;
  h.join(1, "Link");
  h.receive(1, FlagState{0, many(0, kMaxFlagEntries)}, kChannelProgress);
  h.receive(1, FlagState{0, many(100'000, kMaxFlagEntries)}, kChannelProgress);
  h.receive(1, FlagState{0, many(200'000, kMaxFlagEntries)}, kChannelProgress);
  h.receive(1, FlagState{0, {flag(999'999, 1)}}, kChannelProgress);
  CHECK(h.session.flag_count() == 3 * kMaxFlagEntries + 1);
  h.clear();

  h.join(2, "Zelda");
  auto parts = messages_of<FlagSnapshot>(h, 2);
  REQUIRE(parts.size() == 4);
  std::size_t total = 0;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    CHECK(parts[i].part == i);
    CHECK(parts[i].part_count == 4);
    total += parts[i].flags.size();
  }
  CHECK(total == 3 * kMaxFlagEntries + 1);
}

TEST_CASE("a new host's snapshot merges in, on a clash the server's value stays") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.receive(1, FlagState{0, {flag(1, 1), flag(2, 7)}}, kChannelProgress);
  h.session.disconnected(1, h.now);
  h.collect();
  REQUIRE(h.session.host() == std::optional<std::uint8_t>{2});
  h.clear();

  // Player 2's save has flag 1 the same, flag 2 different and flag 3 new.
  h.receive(2, FlagSnapshot{0, 1, {flag(1, 1), flag(2, 0), flag(3, 4)}}, kChannelProgress);
  auto to_host = messages_of<FlagState>(h, 2);
  REQUIRE(to_host.size() == 1);
  CHECK(to_host[0] == FlagState{2, {flag(2, 7)}});
  auto to_other = messages_of<FlagState>(h, 3);
  REQUIRE(to_other.size() == 1);
  CHECK(to_other[0] == FlagState{2, {flag(3, 4)}});
  CHECK(h.session.flag_count() == 3);
  CHECK(h.session.stats().flag_clashes == 1);
  CHECK(h.session.stats().snapshot_parts == 1);

  // The same table again: nothing new, nothing differs, nothing sent.
  h.clear();
  h.receive(2, FlagSnapshot{0, 1, {flag(1, 1), flag(2, 7), flag(3, 4)}}, kChannelProgress);
  CHECK(h.sent.empty());

  h.join(4, "Darunia");
  auto snap = messages_of<FlagSnapshot>(h, 4);
  REQUIRE(snap.size() == 1);
  CHECK(snap[0].flags == std::vector<FlagEntry>{flag(1, 1), flag(2, 7), flag(3, 4)});
}

TEST_CASE("64-bit keys are kept, merged and sent to joiners beside named flags") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  // Key 5 and named hash 5 are two flags.
  h.receive(1, FlagState{0, {flag(5, 1), key64(5, 1), key64(0x2fa4c1d09b7e6a35ull, 0)}},
            kChannelProgress);
  CHECK(h.session.flag_count() == 3);
  auto st = only_message_to<FlagState>(h, 2);
  REQUIRE(st.has_value());
  CHECK(st->flags.size() == 3);

  h.receive(1, FlagState{0, {key64(0x2fa4c1d09b7e6a35ull, 1)}}, kChannelProgress);
  CHECK(h.session.flag_count() == 3);

  // Player 1 leaves; player 2's save clashes on one key and adds another.
  h.session.disconnected(1, h.now);
  h.collect();
  REQUIRE(h.session.host() == std::optional<std::uint8_t>{2});
  h.clear();
  h.receive(2, FlagSnapshot{0, 1, {key64(5, 0), key64(6, 1)}}, kChannelProgress);
  auto to_host = messages_of<FlagState>(h, 2);
  REQUIRE(to_host.size() == 1);
  CHECK(to_host[0] == FlagState{2, {key64(5, 1)}});
  CHECK(h.session.flag_count() == 4);

  h.join(3, "Saria");
  auto snap = messages_of<FlagSnapshot>(h, 3);
  REQUIRE(snap.size() == 1);
  CHECK(snap[0].flags == std::vector<FlagEntry>{flag(5, 1), key64(5, 1), key64(6, 1),
                                                key64(0x2fa4c1d09b7e6a35ull, 1)});
}

TEST_CASE("the table is kept while anyone is in and forgotten when the session empties") {
  Harness h;
  h.join(1, "Link");
  h.receive(1, FlagState{0, {flag(1, 1)}}, kChannelProgress);
  h.session.disconnected(1, h.now);
  h.collect();
  CHECK(h.session.host() == std::nullopt);
  CHECK(h.session.flag_count() == 0);
  h.clear();
  h.join(2, "Zelda");
  CHECK(h.session.host() == std::optional<std::uint8_t>{1});
  CHECK(messages_of<FlagSnapshot>(h, 2) == std::vector<FlagSnapshot>{FlagSnapshot{0, 1, {}}});
}

TEST_CASE("the flag table has a size limit, values past it are relayed but not kept") {
  SessionConfig small;
  small.max_flags = 2;
  Harness h(small);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(1, FlagState{0, {flag(1, 1), flag(2, 1), flag(3, 1)}}, kChannelProgress);
  CHECK(h.session.flag_count() == 2);
  CHECK(h.session.stats().flag_table_full == 1);
  auto st = only_message_to<FlagState>(h, 2);
  REQUIRE(st.has_value());
  CHECK(st->flags.size() == 3);
  // An existing key still takes a new value.
  h.receive(1, FlagState{0, {flag(1, 5)}}, kChannelProgress);
  CHECK(h.session.stats().flag_table_full == 1);
}

TEST_CASE("a host snapshot past the size limit is relayed but not kept, like a flag state") {
  SessionConfig small;
  small.max_flags = 2;
  Harness h(small);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(1, FlagSnapshot{0, 1, {flag(1, 1), flag(2, 1), flag(3, 1)}}, kChannelProgress);
  CHECK(h.session.flag_count() == 2);
  CHECK(h.session.stats().flag_table_full == 1);
  auto st = only_message_to<FlagState>(h, 2);
  REQUIRE(st.has_value());
  CHECK(st->flags.size() == 3);
}

TEST_CASE("a host leaving halfway through its snapshot: parts merged so far stay") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  // Part 0 of 2 comes, then the host leaves before part 1.
  h.receive(1, FlagSnapshot{0, 2, {flag(1, 1)}}, kChannelProgress);
  // Player 2 is not the host yet: its snapshot is dropped.
  h.receive(2, FlagSnapshot{0, 1, {flag(2, 2)}}, kChannelProgress);
  CHECK(h.session.stats().flag_refused == 1);
  CHECK(h.session.flag_count() == 1);
  h.session.disconnected(1, h.now);
  h.collect();
  REQUIRE(h.session.host() == std::optional<std::uint8_t>{2});
  h.clear();
  // Now it hosts, and its table merges in over what part 0 left.
  h.receive(2, FlagSnapshot{0, 1, {flag(1, 9), flag(2, 2)}}, kChannelProgress);
  CHECK(messages_of<FlagState>(h, 2) == std::vector<FlagState>{FlagState{2, {flag(1, 1)}}});
  CHECK(messages_of<FlagState>(h, 3) == std::vector<FlagState>{FlagState{2, {flag(2, 2)}}});
  CHECK(h.session.flag_count() == 2);
  // A later joiner gets both.
  h.join(4, "Darunia");
  auto snap = messages_of<FlagSnapshot>(h, 4);
  REQUIRE(snap.size() == 1);
  CHECK(snap[0].flags == std::vector<FlagEntry>{flag(1, 1), flag(2, 2)});
}

TEST_CASE("a size limit set past what a snapshot can carry still keeps and sends the table") {
  SessionConfig huge;
  huge.max_flags = static_cast<std::size_t>(-1);
  Harness h(huge);
  h.join(1, "Link");
  h.receive(1, FlagState{0, many(1, 10)}, kChannelProgress);
  CHECK(h.session.flag_count() == 10);
  h.clear();
  h.join(2, "Zelda");
  CHECK(messages_of<FlagSnapshot>(h, 2).size() == 1);
}

namespace {

constexpr std::uint32_t kHomePc = 0x0100007F;
constexpr std::uint32_t kOtherPc = 0x0200000A;

// The game of `id` has its WELCOME (it sends its own PING) and all that came with it (it answers the server's PING).
void got_in(Harness& h, ConnectionId id) {
  h.receive(id, Ping{h.now}, kChannelSession);
  h.receive(id, Pong{h.now, h.now}, kChannelSession);
}

// Sends a HELLO on a new connection; returns what that connection was sent.
std::vector<Sent> hello_on(Harness& h, ConnectionId id, const std::string& nickname,
                           std::optional<std::uint32_t> address) {
  h.clear();
  h.connect(id, address);
  h.receive(id, hello_from(nickname), kChannelSession);
  return h.to(id);
}

// The same, but the connection first shows a REJOIN_CLAIM with that token.
std::vector<Sent> rejoin_on(Harness& h, ConnectionId id, const std::string& nickname,
                            std::optional<std::uint32_t> address, const RejoinTokenBytes& token) {
  h.clear();
  h.connect(id, address);
  h.receive(id, RejoinClaim{token}, kChannelSession);
  h.receive(id, hello_from(nickname), kChannelSession);
  return h.to(id);
}

// The token connection `id` holds (REQUIREs one).
RejoinTokenBytes token_of(const Harness& h, ConnectionId id) {
  auto it = h.tokens.find(id);
  REQUIRE(it != h.tokens.end());
  return it->second;
}

RefuseReason refused_reason(const std::vector<Sent>& msgs) {
  REQUIRE(msgs.size() == 1);
  return std::get<Refused>(msgs[0].message).reason;
}

}  // namespace

TEST_CASE("a killed build restarted on the same PC takes its old place after 1 s quiet") {
  Harness h;
  h.join(1, "Link", kHomePc);
  h.join(2, "Zelda", kOtherPc);
  h.join(3, "Saria", kOtherPc);
  // Link's build is killed: nothing more from connection 1. The others talk.
  h.now += 1'000'000;
  h.receive(2, Ping{h.now}, kChannelSession);

  auto msgs = rejoin_on(h, 9, "link", kHomePc, token_of(h, 1));
  REQUIRE(!msgs.empty());
  const auto* w = std::get_if<Welcome>(&msgs[0].message);
  REQUIRE(w != nullptr);
  CHECK(w->player_number == 1);  // its old number, not just the lowest free
  REQUIRE(w->players.size() == 2);
  CHECK(w->players[0].nickname == "Zelda");
  CHECK(h.dropped == std::vector<ConnectionId>{1});
  for (ConnectionId other : {2u, 3u}) {
    auto seen = h.to(other);
    // Left, the host handed on (Link hosted), then joined again.
    REQUIRE(seen.size() >= 3);
    CHECK(std::get<PlayerLeft>(seen[0].message) == PlayerLeft{1, LeaveReason::timed_out});
    CHECK(std::get<Host>(seen[1].message) == Host{2});
    CHECK(std::get<PlayerJoined>(seen[2].message) == PlayerJoined{1, "link"});
  }
  CHECK(h.session.player_count() == 3);
  CHECK(h.session.player_number(9) == std::optional<std::uint8_t>{1});
  CHECK(h.session.stats().rejoined == 1);
  CHECK(h.session.stats().dropped() == 0);

  // ENet reporting the old peer gone later changes nothing.
  h.clear();
  h.session.disconnected(1, h.now);
  h.collect();
  CHECK(h.sent.empty());
  CHECK(h.session.player_count() == 3);
}

// fix-rejoin-stale-save-0143: a game that drops and comes back by itself plays on (its join is a stay,
// coop_auto_rejoin.h AfterJoined), so it asks for no save. A host's save load while it was away is made up to it:
// the table as the host's FLAG_RESET (after the snapshot), the load's BOSS_ALIVE, and a SAVE_ASK in its name.
namespace {
// Host Link (connection 1, another PC); Zelda (2, kHomePc) goes quiet and comes back on connection 9.
void zelda_drops(Harness& h) {
  h.join(1, "Link", kOtherPc);
  h.join(2, "Zelda", kHomePc);
  h.receive(1, FlagState{0, {flag(5, 1), flag(6, 1)}}, kChannelProgress);
  h.now += 1'500'000;   // Zelda quiet past rejoin_stale_us; the host talks
  h.receive(1, Ping{h.now}, kChannelSession);
}
}  // namespace

TEST_CASE("rejoin while its room waits for the host's game id: no save load before its FLAG_LOAD and snapshot") {
  Harness h;
  first_group(h);
  h.join(11, "Saria", kOtherPc);  // another group hosts, its game id is not in yet: a guest waits (room_wait)
  h.join(12, "Zelda", kHomePc);
  REQUIRE(loads_of(h, 12).empty());
  h.now += 1'500'000;  // Zelda quiet past rejoin_stale_us; the host talks and loads a save
  h.receive(11, Ping{h.now}, kChannelSession);
  h.receive(11, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
  const auto token = token_of(h, 12);
  h.clear();
  const auto msgs = rejoin_on(h, 9, "Zelda", kHomePc, token);
  REQUIRE(!msgs.empty());
  REQUIRE(std::get_if<Welcome>(&msgs[0].message) != nullptr);
  REQUIRE(loads_of(h, 9).empty());  // still waiting
  CHECK(messages_of<FlagReset>(h, 9).empty());
  CHECK(h.session.stats().rejoin_load_resyncs == 0);
  h.receive(11, plays(kGameC), kChannelSession);  // another game: a new room, its numbers start again
  h.collect();
  REQUIRE(loads_of(h, 9).size() == 1);
  CHECK(loads_of(h, 9).back().load == 0);
  CHECK(messages_of<FlagReset>(h, 9).empty());
}

TEST_CASE("rejoin after a host's save load: the rejoiner gets that load, the host is asked for its save") {
  Harness h;
  zelda_drops(h);
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);   // the host loads an older save: flag 5 back to 0
  h.receive(1, BossAlive{0, 0x03e0, 0x0020}, kChannelProgress);
  h.clear();
  auto msgs = rejoin_on(h, 9, "Zelda", kHomePc, token_of(h, 2));
  REQUIRE(!msgs.empty());
  REQUIRE(std::get_if<Welcome>(&msgs[0].message) != nullptr);
  CHECK(h.session.player_number(9) == std::optional<std::uint8_t>{2});
  // The snapshot first, then the load as the host's FLAG_RESET (the whole table, 0s included), then BOSS_ALIVE.
  const auto resets = messages_of<FlagReset>(h, 9);
  REQUIRE(resets.size() == 1);
  CHECK(resets[0].player_number == 1);
  CHECK(resets[0].flags.size() == 2);
  CHECK(std::find(resets[0].flags.begin(), resets[0].flags.end(), flag(5, 0)) != resets[0].flags.end());
  CHECK(messages_of<BossAlive>(h, 9) == std::vector<BossAlive>{BossAlive{1, 0x03e0, 0x0020}});
  std::size_t snapshot_at = 0, reset_at = 0;
  for (std::size_t i = 0; i < msgs.size(); ++i) {
    if (std::holds_alternative<FlagSnapshot>(msgs[i].message)) snapshot_at = i;
    if (std::holds_alternative<FlagReset>(msgs[i].message)) {
      reset_at = i;
      CHECK(msgs[i].channel == kChannelProgress);
    }
  }
  CHECK(snapshot_at < reset_at);
  // The host's save, asked in the rejoiner's name (as Resync from host asks).
  CHECK(messages_of<SaveAsk>(h, 1) == std::vector<SaveAsk>{SaveAsk{2}});
  CHECK(h.session.stats().rejoin_load_resyncs == 1);
  // Nobody else is sent the load again.
  CHECK(messages_of<FlagReset>(h, 1).empty());
}

TEST_CASE("rejoin after a host load and a boss beaten since: BOSS_ALIVE has it beaten, its death after the reset") {
  // fix-rejoin-stale-save-0143 round 2: the rejoiner's game keeps the boss the group beat after the load.
  Harness h;
  zelda_drops(h);
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);   // the host loads a save: Gohma (0) and 1 alive
  h.receive(1, BossAlive{0, 0x0003, 0x0003}, kChannelProgress);
  {
    PlayerSample there;  // fix-spawn-grief-0144: a boss death is kept only from a game in that scene
    there.time.server_time_us = 1;
    there.scene = "InsideTheDekuTree";
    h.receive(1, there, kChannelPlayerSamples);
  }
  h.receive(1, BossScene{0, "InsideTheDekuTree", 0, BossSceneKind::outro_start, {}}, kChannelSession);  // beaten again
  h.clear();
  auto msgs = rejoin_on(h, 9, "Zelda", kHomePc, token_of(h, 2));
  CHECK(messages_of<BossAlive>(h, 9) == std::vector<BossAlive>{BossAlive{1, 0x0003, 0x0002}});
  std::size_t reset_at = msgs.size(), death_at = msgs.size();
  for (std::size_t i = 0; i < msgs.size(); ++i) {
    if (std::holds_alternative<FlagReset>(msgs[i].message) && reset_at == msgs.size()) reset_at = i;
    if (const auto* d = std::get_if<BossScene>(&msgs[i].message); d && d->boss == 0 && d->kind == BossSceneKind::outro_end) {
      death_at = i;
    }
  }
  REQUIRE(reset_at < msgs.size());
  REQUIRE(death_at < msgs.size());
  CHECK(reset_at < death_at);   // told after the load it missed: its game keeps it (Record::MarkReset)
  // The players in during the load are sent nothing again.
  CHECK(messages_of<BossAlive>(h, 1).empty());
}

TEST_CASE("rejoin after a kept host load (row 360, no FLAG_RESET): the host's save is asked for it, nothing reset") {
  Harness h;
  zelda_drops(h);
  SavePart part;
  part.to_player = 0;   // every guest: the host's save for its load
  part.transfer_id = 7;
  part.reason = SaveReason::host_load;
  part.total_size = 3;
  part.crc32 = 0x1234;
  part.data = {1, 2, 3};
  h.receive(1, part, kChannelSession);
  h.clear();
  rejoin_on(h, 9, "Zelda", kHomePc, token_of(h, 2));
  CHECK(messages_of<FlagReset>(h, 9).empty());
  CHECK(messages_of<BossAlive>(h, 9).empty());
  CHECK(messages_of<SaveAsk>(h, 1) == std::vector<SaveAsk>{SaveAsk{2}});
  CHECK(h.session.stats().rejoin_load_resyncs == 1);
}

TEST_CASE("rejoin after the host sent its save to one asker only: nothing made up") {
  Harness h;
  zelda_drops(h);
  SavePart part;
  part.to_player = 2;
  part.transfer_id = 7;
  part.reason = SaveReason::join;   // an asker's save, not a load
  part.total_size = 3;
  part.crc32 = 0x1234;
  part.data = {1, 2, 3};
  h.receive(1, part, kChannelSession);
  h.clear();
  rejoin_on(h, 9, "Zelda", kHomePc, token_of(h, 2));
  CHECK(messages_of<SaveAsk>(h, 1).empty());
  CHECK(h.session.stats().rejoin_load_resyncs == 0);
}

TEST_CASE("rejoin with no host load while away: a stay as before, nothing made up") {
  Harness h;
  h.join(1, "Link", kOtherPc);
  h.join(2, "Zelda", kHomePc);
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);   // a load long before the drop
  h.now += 5'000'000;
  h.receive(2, Ping{h.now}, kChannelSession);
  h.now += 1'500'000;
  h.receive(1, Ping{h.now}, kChannelSession);
  h.clear();
  auto msgs = rejoin_on(h, 9, "Zelda", kHomePc, token_of(h, 2));
  REQUIRE(!msgs.empty());
  CHECK(messages_of<FlagSnapshot>(h, 9).size() == 1);
  CHECK(messages_of<FlagReset>(h, 9).empty());
  CHECK(messages_of<BossAlive>(h, 9).empty());
  CHECK(messages_of<SaveAsk>(h, 1).empty());
  CHECK(h.session.stats().rejoin_load_resyncs == 0);
}

TEST_CASE("rejoin after a timeout and a host load: the token is kept, the load made up once") {
  Harness h;
  zelda_drops(h);
  // Zelda's connection times out; the host goes on and loads a save.
  h.session.disconnected(2, h.now + 10'000'000);
  h.now += 10'000'000;
  h.receive(1, FlagReset{0, {flag(6, 0)}}, kChannelProgress);
  h.clear();
  const RejoinTokenBytes token = token_of(h, 2);
  rejoin_on(h, 9, "Zelda", kHomePc, token);
  CHECK(messages_of<FlagReset>(h, 9).size() == 1);
  CHECK(messages_of<BossAlive>(h, 9).empty());   // (this load's BOSS_ALIVE not in yet: it goes to Zelda as to all)
  CHECK(messages_of<SaveAsk>(h, 1) == std::vector<SaveAsk>{SaveAsk{2}});
  // A new connection showing the same old token again gets nothing more: that token was spent.
  h.session.disconnected(9, h.now);
  h.clear();
  rejoin_on(h, 10, "Zelda", kHomePc, token);
  CHECK(messages_of<FlagReset>(h, 10).empty());
  CHECK(messages_of<SaveAsk>(h, 1).empty());
}

// design-player-left-hold-0153 phase 2: the server's own drop, or a game that said it joins again by itself.
TEST_CASE("a transport drop heard a moment ago is timed out, a plain close is left") {
  std::vector<std::string> log;
  SessionConfig config;
  config.log = [&log](const std::string& line) { log.push_back(line); };
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  h.now += 100'000;
  h.session.disconnected(2, h.now, "round trip 40 ms", /*drop=*/true);
  h.session.disconnected(3, h.now, "round trip 40 ms");
  h.collect();
  CHECK(messages_of<PlayerLeft>(h, 1) ==
        std::vector<PlayerLeft>{{2, LeaveReason::timed_out}, {3, LeaveReason::left}});
  const auto said = [&log](const std::string& part) {
    return std::any_of(log.begin(), log.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
  };
  CHECK(said("left: Zelda (dropped, last packet 100 ms ago; round trip 40 ms)"));
  CHECK(said("left: Saria (the connection closed, last packet 100 ms ago; round trip 40 ms)"));
}

TEST_CASE("rejoin after a drop heard a moment ago and a host load: the load is made up, after a leave it is not") {
  for (const bool drop : {true, false}) {
    CAPTURE(drop);
    Harness h;
    h.join(1, "Link", kOtherPc);
    h.join(2, "Zelda", kHomePc);
    h.session.disconnected(2, h.now, {}, drop);
    h.now += 1'000'000;
    h.receive(1, FlagReset{0, {flag(6, 0)}}, kChannelProgress);
    h.clear();
    rejoin_on(h, 9, "Zelda", kHomePc, token_of(h, 2));
    CHECK(messages_of<FlagReset>(h, 9).size() == (drop ? 1u : 0u));
    CHECK(h.session.stats().rejoin_load_resyncs == (drop ? 1u : 0u));
  }
}

// phase 3: the drop came just after the load, so its game may have it already; the acked number tells.
TEST_CASE("rejoin just after a host load its game said it has: the load is not reset again, the rest of it is sent") {
  for (const bool acked : {true, false}) {
    CAPTURE(acked);
    Harness h;
    h.join(1, "Link", kOtherPc);
    h.join(2, "Zelda", kHomePc);
    h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
    h.receive(1, BossAlive{0, 0x0003, 0x0003}, kChannelProgress);
    h.now += 500'000;
    if (acked) h.receive(2, FlagLoad{h.room(), 1}, kChannelProgress);
    h.session.disconnected(2, h.now, {}, /*drop=*/true);
    h.now += 500'000;
    rejoin_on(h, 9, "Zelda", kHomePc, token_of(h, 2));
    CHECK(messages_of<FlagReset>(h, 9).size() == (acked ? 0u : 1u));   // (a reset drops the counts it still owes)
    CHECK(messages_of<BossAlive>(h, 9).size() == 1);
    CHECK(messages_of<SaveAsk>(h, 1).size() == 1);
    // Given again, the load has the number the snapshot's ack has too: that ack does not prove it, so it is repeated.
    h.receive(9, FlagLoad{h.room(), 1}, kChannelProgress);
    h.session.disconnected(9, h.now, {}, /*drop=*/true);
    rejoin_on(h, 10, "Zelda", kHomePc, token_of(h, 9));
    CHECK(messages_of<FlagReset>(h, 10).size() == (acked ? 0u : 1u));
  }
}

TEST_CASE("rejoin after a second host load: having the first one does not count for it") {
  Harness h;
  h.join(1, "Link", kOtherPc);
  h.join(2, "Zelda", kHomePc);
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
  h.receive(2, FlagLoad{h.room(), 1}, kChannelProgress);
  h.session.disconnected(2, h.now, {}, /*drop=*/true);
  h.receive(1, FlagReset{0, {flag(6, 0)}}, kChannelProgress);
  rejoin_on(h, 9, "Zelda", kHomePc, token_of(h, 2));
  CHECK(messages_of<FlagReset>(h, 9).size() == 1);
}

// fix-rejoin-token-half-join-0153: the rejoin given the load was lost before the game had its WELCOME.
TEST_CASE("half join: the next rejoin with the first token is given the missed host load again, until the game has it") {
  for (const bool dropped : {false, true}) {
    CAPTURE(dropped);
    Harness h;
    zelda_drops(h);
    const RejoinTokenBytes first = token_of(h, 2);
    h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
    h.receive(1, BossAlive{0, 0x03e0, 0x0020}, kChannelProgress);
    rejoin_on(h, 9, "Zelda", kHomePc, first);
    h.now += 3'000'000;   // (heard long after the load, but only PONGs: no sign of the WELCOME)
    h.receive(9, Pong{h.now, h.now}, kChannelSession);
    h.now += 1'500'000;
    h.receive(1, Ping{h.now}, kChannelSession);
    if (dropped) h.session.disconnected(9, h.now, {}, /*drop=*/true);
    rejoin_on(h, 10, "Zelda", kHomePc, first);
    CHECK(h.session.player_number(10) == std::optional<std::uint8_t>{2});
    CHECK(messages_of<FlagReset>(h, 10).size() == 1);
    CHECK(messages_of<BossAlive>(h, 10).size() == 1);
    CHECK(messages_of<SaveAsk>(h, 1) == std::vector<SaveAsk>{SaveAsk{2}});
    // In now: the first token is spent, and the load is made up no more.
    got_in(h, 10);
    h.now += 1'500'000;
    h.receive(1, Ping{h.now}, kChannelSession);
    CHECK(refused_reason(rejoin_on(h, 11, "Zelda", kHomePc, first)) == RefuseReason::name_taken);
    rejoin_on(h, 12, "Zelda", kHomePc, token_of(h, 10));
    CHECK(h.session.player_number(12) == std::optional<std::uint8_t>{2});
    CHECK(messages_of<FlagReset>(h, 12).empty());
    CHECK(messages_of<SaveAsk>(h, 1).empty());
  }
}

TEST_CASE("half join: a load the game said it has before the first drop is not reset at the second try either") {
  for (const bool dropped : {false, true}) {
    CAPTURE(dropped);
    Harness h;
    h.join(1, "Link", kOtherPc);
    h.join(2, "Zelda", kHomePc);
    h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
    h.receive(1, BossAlive{0, 0x0003, 0x0003}, kChannelProgress);
    h.receive(2, FlagLoad{h.room(), 1}, kChannelProgress);
    h.session.disconnected(2, h.now, {}, /*drop=*/true);
    for (const ConnectionId id : {9u, 10u}) {
      CAPTURE(id);
      h.now += 3'000'000;
      rejoin_on(h, id, "Zelda", kHomePc, token_of(h, 2));
      CHECK(messages_of<FlagReset>(h, id).empty());
      CHECK(messages_of<BossAlive>(h, id).size() == 1);
      CHECK(messages_of<SaveAsk>(h, 1).size() == 1);
      if (dropped) h.session.disconnected(id, h.now, {}, /*drop=*/true);
    }
  }
}

// design-player-left-hold-0153 phase 3: a dropped player's seat waits 30 s.
TEST_CASE("seat hold: a third player gets another number, the dropped one comes back to its own") {
  Harness h;
  h.join(1, "Link", kOtherPc);
  h.join(2, "Zelda", kHomePc);
  h.session.disconnected(2, h.now, {}, /*drop=*/true);
  h.collect();
  CHECK(h.session.player_count() == 1);
  CHECK(h.join(3, "Saria", kOtherPc).player_number == 3);
  rejoin_on(h, 9, "Zelda", kHomePc, token_of(h, 2));
  CHECK(h.session.player_number(9) == std::optional<std::uint8_t>{2});
  // Taken once: with Zelda gone for good the number is free.
  h.session.disconnected(9, h.now);
  h.collect();
  CHECK(h.join(10, "Ruto", kOtherPc).player_number == 2);
}

TEST_CASE("seat hold: a leave and a kick keep no seat, nor does seat_hold_us 0") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.session.disconnected(2, h.now);
  h.collect();
  CHECK(h.join(3, "Saria").player_number == 2);
  h.receive(1, LobbyAction{LobbyActionKind::kick, 2}, kChannelSession);
  CHECK(h.join(4, "Ruto").player_number == 2);

  SessionConfig off;
  off.seat_hold_us = 0;
  Harness none(off);
  none.join(1, "Link");
  none.join(2, "Zelda");
  none.session.disconnected(2, none.now, {}, /*drop=*/true);
  none.collect();
  CHECK(none.join(3, "Saria").player_number == 2);
}

TEST_CASE("seat hold: over after 30 s, and a later return still gets the host load it missed") {
  Harness h;
  h.join(1, "Link", kOtherPc);
  h.join(2, "Zelda", kHomePc);
  h.session.disconnected(2, h.now, {}, /*drop=*/true);
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
  for (int s = 0; s < 29; ++s) {
    h.run(1'000'000);
    h.receive(1, Ping{h.now}, kChannelSession);
  }
  CHECK(h.join(3, "Saria", kOtherPc).player_number == 3);
  h.session.disconnected(3, h.now);
  h.run(2'000'000);
  h.receive(1, Ping{h.now}, kChannelSession);
  CHECK(h.join(4, "Ruto", kOtherPc).player_number == 2);
  rejoin_on(h, 9, "Zelda", kHomePc, token_of(h, 2));
  CHECK(h.session.player_number(9) == std::optional<std::uint8_t>{3});
  CHECK(messages_of<FlagReset>(h, 9).size() == 1);
}

TEST_CASE("seat hold: the time the server stood still is not counted") {
  Harness h;
  h.join(1, "Link", kOtherPc);
  h.join(2, "Zelda", kHomePc);
  h.session.disconnected(2, h.now, {}, /*drop=*/true);
  const auto quiet_seconds = [&](int seconds) {
    for (int s = 0; s < seconds; ++s) {
      h.run(1'000'000);
      h.receive(1, Ping{h.now}, kChannelSession);
    }
  };
  quiet_seconds(20);
  h.now += 15'000'000;  // a long load in the hosting game: 35 s since the drop, 20 of them the server's own
  h.receive(1, Ping{h.now}, kChannelSession);
  h.session.tick(h.now, 15'000'000, 0);
  h.collect();
  CHECK(h.join(3, "Saria", kOtherPc).player_number == 3);
  h.session.disconnected(3, h.now);
  quiet_seconds(11);  // 31 s of the server's: over
  CHECK(h.join(4, "Ruto", kOtherPc).player_number == 2);
}

TEST_CASE("seat hold: a held seat never makes a game full, the joiner who needs it gets it") {
  SessionConfig two;
  two.max_players = 2;
  Harness h(two);
  h.join(1, "Link", kOtherPc);
  h.join(2, "Zelda", kHomePc);
  h.session.disconnected(2, h.now, {}, /*drop=*/true);
  h.collect();
  CHECK(h.join(3, "Saria", kOtherPc).player_number == 2);
  CHECK(refused_reason(rejoin_on(h, 9, "Zelda", kHomePc, token_of(h, 2))) == RefuseReason::server_full);
  // Saria's seat now: the old hold's end takes nothing from her.
  h.session.disconnected(3, h.now);
  h.collect();
  rejoin_on(h, 10, "Zelda", kHomePc, token_of(h, 2));
  CHECK(h.session.player_number(10) == std::optional<std::uint8_t>{2});
}

TEST_CASE("seat hold: the number a joiner asks for by itself is not enough for a held seat") {
  Harness h;
  h.join(1, "Link", kOtherPc);
  h.join(2, "Zelda", kHomePc);
  h.session.disconnected(2, h.now, {}, /*drop=*/true);
  h.collect();
  h.connect(3, kHomePc);
  Hello hello = hello_from("Zelda");
  hello.previous_number = 2;
  h.receive(3, hello, kChannelSession);
  CHECK(h.session.player_number(3) == std::optional<std::uint8_t>{3});
}

TEST_CASE("seat hold: a session that empties keeps no seat") {
  Harness h;
  h.join(1, "Link", kOtherPc);
  h.join(2, "Zelda", kHomePc);
  h.session.disconnected(1, h.now, {}, /*drop=*/true);
  h.session.disconnected(2, h.now, {}, /*drop=*/true);
  h.collect();
  CHECK(h.join(3, "Saria", kOtherPc).player_number == 1);
}

TEST_CASE("rejoin after a host load in race mode: each game its own save, nothing made up") {
  Harness h;
  zelda_drops(h);
  h.receive(1, ModSettings{0, {{"coop", "race", "on"}}}, kChannelSession);
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
  h.clear();
  rejoin_on(h, 9, "Zelda", kHomePc, token_of(h, 2));
  CHECK(messages_of<FlagReset>(h, 9).empty());
  CHECK(messages_of<SaveAsk>(h, 1).empty());
  CHECK(h.session.stats().rejoin_load_resyncs == 0);
}

TEST_CASE("a new join (no token) after a host load is not given the load: it takes the host's save itself") {
  Harness h;
  zelda_drops(h);
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);
  h.clear();
  h.join(3, "Saria", kOtherPc);
  CHECK(messages_of<FlagReset>(h, 3).empty());
  CHECK(messages_of<SaveAsk>(h, 1).empty());
}

TEST_CASE("a rejoining host hands over as on any leave, alone it hosts again with the table") {
  Harness h;
  h.join(1, "Link", kHomePc);
  h.join(2, "Zelda", kOtherPc);
  h.receive(1, FlagState{0, {FlagEntry{0x1234, 0, FlagKind::boolean, 1}}}, kChannelProgress);
  h.now += 1'500'000;
  auto msgs = rejoin_on(h, 9, "Link", kHomePc, token_of(h, 1));
  CHECK(h.session.host() == std::optional<std::uint8_t>{2});
  CHECK(messages_of<Host>(h, 2) == std::vector<Host>{Host{2}});
  CHECK(messages_of<Host>(h, 9) == std::vector<Host>{Host{2}});
  // The table the old host built is kept and sent to the rejoiner.
  CHECK(h.session.flag_count() == 1);
  CHECK(messages_of<FlagSnapshot>(h, 9).size() == 1);

  Harness solo;
  solo.join(1, "Link", kHomePc);
  solo.now += 1'000'000;
  auto again = rejoin_on(solo, 9, "Link", kHomePc, token_of(solo, 1));
  REQUIRE(std::holds_alternative<Welcome>(again[0].message));
  CHECK(std::get<Welcome>(again[0].message).player_number == 1);
  CHECK(solo.session.host() == std::optional<std::uint8_t>{1});
}

TEST_CASE("a rejoin into a full session takes the old place instead of being refused as full") {
  SessionConfig four;
  four.max_players = 4;
  Harness h(four);
  h.join(1, "Link", kHomePc);
  h.join(2, "Zelda", kOtherPc);
  h.join(3, "Saria", kOtherPc);
  h.join(4, "Darunia", kOtherPc);
  h.now += 1'000'000;
  auto msgs = rejoin_on(h, 9, "Link", kHomePc, token_of(h, 1));
  REQUIRE(std::holds_alternative<Welcome>(msgs[0].message));
  CHECK(h.session.player_count() == 4);
  // A fifth name is still refused as full.
  CHECK(refused_reason(hello_on(h, 10, "Ruto", kHomePc)) == RefuseReason::server_full);
}

TEST_CASE("a live player's name stays refused, from any PC, another PC never takes over") {
  Harness h;
  h.join(1, "Link", kHomePc);
  h.join(2, "Zelda", kOtherPc);

  // Same PC, but Link was heard 999 ms ago: still a live player.
  h.now += 999'000;
  CHECK(refused_reason(hello_on(h, 10, "Link", kHomePc)) == RefuseReason::name_taken);
  // Another PC, however long Link has been quiet.
  h.now += 5'000'000;
  CHECK(refused_reason(hello_on(h, 11, "LINK", kOtherPc)) == RefuseReason::name_taken);
  // A connection with no address never takes over.
  CHECK(refused_reason(hello_on(h, 12, "Link", std::nullopt)) == RefuseReason::name_taken);
  CHECK(h.dropped == std::vector<ConnectionId>{12});  // only the refused one
  CHECK(h.session.player_number(1) == std::optional<std::uint8_t>{1});
  CHECK(h.session.stats().rejoined == 0);

  // Link answers again: a later same-PC HELLO is refused too.
  h.receive(1, Ping{h.now}, kChannelSession);
  h.now += 100'000;
  CHECK(refused_reason(hello_on(h, 13, "Link", kHomePc)) == RefuseReason::name_taken);
}

TEST_CASE("rejoin_stale_us 0 turns the takeover off") {
  SessionConfig config;
  config.rejoin_stale_us = 0;
  Harness h(config);
  h.join(1, "Link", kHomePc);
  h.now += 9'000'000;
  CHECK(refused_reason(rejoin_on(h, 9, "Link", kHomePc, token_of(h, 1))) ==
        RefuseReason::name_taken);
  CHECK(h.session.player_number(1) == std::optional<std::uint8_t>{1});
}

TEST_CASE("issue 163: without the rejoin token a quiet player's place is never taken") {
  Harness h;
  // Two players behind one router: the same public address.
  h.join(1, "Link", kHomePc);
  h.join(2, "Zelda", kHomePc);
  h.now += 5'000'000;  // Link stalls for 5 s; Zelda talks
  h.receive(2, Ping{h.now}, kChannelSession);

  // Zelda's PC (or anyone there) asks for Link's name: no token, refused.
  CHECK(refused_reason(hello_on(h, 9, "Link", kHomePc)) == RefuseReason::name_taken);
  // With Zelda's own token, not Link's: refused too.
  CHECK(refused_reason(rejoin_on(h, 10, "Link", kHomePc, token_of(h, 2))) ==
        RefuseReason::name_taken);
  // A made-up token: refused.
  RejoinTokenBytes guess{};
  guess.fill(0x5A);
  CHECK(refused_reason(rejoin_on(h, 11, "Link", kHomePc, guess)) == RefuseReason::name_taken);
  CHECK(h.session.player_number(1) == std::optional<std::uint8_t>{1});
  CHECK(h.session.stats().rejoined == 0);
  CHECK(h.session.stats().rejoin_no_token == 3);

  // Link's own token from another address: still refused (the address rule stays).
  CHECK(refused_reason(rejoin_on(h, 12, "Link", kOtherPc, token_of(h, 1))) ==
        RefuseReason::name_taken);
  // Link's own token while Link is live: refused.
  h.receive(1, Ping{h.now}, kChannelSession);
  CHECK(refused_reason(rejoin_on(h, 13, "Link", kHomePc, token_of(h, 1))) ==
        RefuseReason::name_taken);
  CHECK(h.session.player_number(1) == std::optional<std::uint8_t>{1});

  // Link quiet again and its own build comes back with its token: it rejoins.
  h.now += 1'000'000;
  h.receive(2, Ping{h.now}, kChannelSession);
  auto msgs = rejoin_on(h, 14, "Link", kHomePc, token_of(h, 1));
  REQUIRE(!msgs.empty());
  REQUIRE(std::holds_alternative<Welcome>(msgs[0].message));
  CHECK(std::get<Welcome>(msgs[0].message).player_number == 1);
  CHECK(h.session.stats().rejoined == 1);
  CHECK(h.session.player_number(2) == std::optional<std::uint8_t>{2});
  // fix-progress-loss-count-drops-0152: the link it left is closed at once (it would send its unacked messages to the
  // new connection's socket for as long as it stayed open); the refused ones close once their REFUSED is out.
  CHECK(h.dropped_now == std::vector<ConnectionId>{1});
  CHECK(std::count(h.dropped.begin(), h.dropped.end(), ConnectionId{1}) == 1);
}

TEST_CASE("issue 163: every WELCOME comes with a fresh token, an old one is spent") {
  Harness h;
  h.join(1, "Link", kHomePc);
  h.join(2, "Zelda", kOtherPc);
  const RejoinTokenBytes first = token_of(h, 1);
  CHECK(first != token_of(h, 2));
  h.now += 1'000'000;
  auto back = rejoin_on(h, 9, "Link", kHomePc, first);
  REQUIRE(!back.empty());
  REQUIRE(std::holds_alternative<Welcome>(back[0].message));
  const RejoinTokenBytes second = token_of(h, 9);
  CHECK(second != first);
  // The first token no longer takes the place over.
  h.now += 1'000'000;
  got_in(h, 9);   // (until then its game may still hold the first one: "half join" below)
  h.now += 1'000'000;
  CHECK(refused_reason(rejoin_on(h, 10, "Link", kHomePc, first)) == RefuseReason::name_taken);
  CHECK(h.session.player_number(9) == std::optional<std::uint8_t>{1});
}

TEST_CASE("issue 163: a REJOIN_CLAIM after HELLO is dropped and never relayed") {
  Harness h;
  h.join(1, "Link", kHomePc);
  h.join(2, "Zelda", kOtherPc);
  h.clear();
  h.receive(2, RejoinClaim{token_of(h, 1)}, kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().stray_rejoin_claim == 1);
  // Who may send which, and on which channel.
  CHECK_FALSE(may_send(Sender::client, MessageType::rejoin_token));
  CHECK_FALSE(may_send(Sender::server, MessageType::rejoin_claim));
  CHECK(allowed_on_channel(MessageType::rejoin_claim, kChannelSession));
  CHECK_FALSE(allowed_on_channel(MessageType::rejoin_claim, kChannelProgress));
}

TEST_CASE("issue 163: a rejoin with a join password shows the token, then the proof") {
  SessionConfig config;
  config.join_password = "kokiri";
  Harness h(config);
  auto join_with_proof = [&](ConnectionId id, const std::string& name,
                             std::optional<RejoinTokenBytes> token) {
    h.clear();
    h.connect(id, kHomePc);
    if (token) h.receive(id, RejoinClaim{*token}, kChannelSession);
    h.receive(id, hello_from(name), kChannelSession);
    const auto challenge = only_message_to<JoinChallenge>(h, id);
    REQUIRE(challenge.has_value());
    h.clear();
    h.receive(id, JoinProof{h.proof("kokiri", challenge->nonce)}, kChannelSession);
    return h.to(id);
  };
  auto first = join_with_proof(1, "Link", std::nullopt);
  REQUIRE(!first.empty());
  REQUIRE(std::holds_alternative<Welcome>(first[0].message));
  h.now += 1'000'000;
  // The password alone does not take the place over (a housemate knows it).
  CHECK(refused_reason(join_with_proof(9, "Link", std::nullopt)) == RefuseReason::name_taken);
  auto with_token = join_with_proof(10, "Link", token_of(h, 1));
  REQUIRE(!with_token.empty());
  REQUIRE(std::holds_alternative<Welcome>(with_token[0].message));
  CHECK(h.session.stats().rejoined == 1);
}

TEST_CASE("a new join password: players who were in may rejoin with the old one, only with their token") {
  SessionConfig config;
  config.join_password = "kokiri";
  Harness h(config);
  auto join = [&](ConnectionId id, const std::string& name, const std::string& password,
                  std::optional<RejoinTokenBytes> token, std::uint32_t address = kHomePc) {
    h.clear();
    h.connect(id, address);
    if (token) h.receive(id, RejoinClaim{*token}, kChannelSession);
    h.receive(id, hello_from(name), kChannelSession);
    const auto challenge = only_message_to<JoinChallenge>(h, id);
    REQUIRE(challenge.has_value());
    h.clear();
    h.receive(id, JoinProof{h.proof(password, challenge->nonce)}, kChannelSession);
    return h.to(id);
  };
  auto welcomed = [](const std::vector<Sent>& msgs) {
    return !msgs.empty() && std::holds_alternative<Welcome>(msgs[0].message);
  };
  REQUIRE(welcomed(join(1, "Link", "kokiri", std::nullopt)));
  REQUIRE(welcomed(join(2, "Zelda", "kokiri", std::nullopt, kOtherPc)));
  h.session.set_join_password("deku-tree");
  CHECK(h.session.old_password_count() == 2);
  CHECK(h.session.join_password() == "deku-tree");

  // Link's game drops; its auto-rejoin still knows "kokiri" and shows its token: back in, same place.
  h.now += 1'000'000;
  REQUIRE(welcomed(join(9, "Link", "kokiri", token_of(h, 1))));
  CHECK(h.session.stats().rejoin_old_password == 1);
  CHECK(h.session.stats().rejoined == 1);
  CHECK(h.session.player_number(9) == std::optional<std::uint8_t>{1});
  CHECK(h.session.old_password_count() == 3);   // (its new token and, until its game has that one, the one it showed)
  got_in(h, 9);
  CHECK(h.session.old_password_count() == 2);   // (its new token took the used one's place)

  // The old password without a token, or with another's token, is a wrong one.
  const std::uint64_t bad = h.session.stats().bad_password;
  CHECK(refused_reason(join(20, "Saria", "kokiri", std::nullopt)) == RefuseReason::bad_password);
  CHECK(refused_reason(join(21, "Saria", "kokiri", token_of(h, 1))) == RefuseReason::bad_password);   // (used up)
  CHECK(h.session.stats().bad_password == bad + 2);

  // A player who leaves (or is kicked) has no way back with the old one: the host may have changed it for that.
  h.session.disconnected(2, h.now);   // (closed at once: left)
  CHECK(h.session.old_password_count() == 1);
  CHECK(refused_reason(join(22, "Zelda", "kokiri", token_of(h, 2), kOtherPc)) == RefuseReason::bad_password);

  // A lost connection keeps it, also once the old place timed out and is gone.
  h.now += 20'000'000;
  h.session.disconnected(9, h.now);   // (silent: timed out)
  CHECK(h.session.player_count() == 0);
  REQUIRE(welcomed(join(23, "Link", "kokiri", token_of(h, 9))));
  CHECK(h.session.stats().rejoin_old_password == 2);
  got_in(h, 23);

  // So does one the server dropped, or whose game joins again by itself, however recently it was heard.
  h.session.disconnected(23, h.now, {}, /*drop=*/true);
  CHECK(h.session.old_password_count() == 1);
  REQUIRE(welcomed(join(28, "Link", "kokiri", token_of(h, 23))));
  CHECK(h.session.stats().rejoin_old_password == 3);
  got_in(h, 28);

  // The new password lets anyone in; a second change keeps what each game knows.
  REQUIRE(welcomed(join(24, "Mido", "deku-tree", std::nullopt, kOtherPc)));
  h.session.set_join_password("lost-woods");
  CHECK(h.session.old_password_count() == 2);   // (Link: kokiri, Mido: deku-tree)
  h.now += 1'000'000;
  REQUIRE(welcomed(join(25, "Mido", "deku-tree", token_of(h, 24), kOtherPc)));
  CHECK(refused_reason(join(26, "Link", "deku-tree", token_of(h, 28))) == RefuseReason::bad_password);
  REQUIRE(welcomed(join(27, "Link", "kokiri", token_of(h, 28))));
}

// fix-rejoin-token-half-join-0153: the server let a rejoin in, but its WELCOME and REJOIN_TOKEN never reached the
// game, which shows the token (and the password) it had once more.
namespace {
std::vector<Sent> password_join(Harness& h, ConnectionId id, const std::string& name, const std::string& password,
                                std::optional<RejoinTokenBytes> token, std::uint32_t address) {
  h.clear();
  h.connect(id, address);
  if (token) h.receive(id, RejoinClaim{*token}, kChannelSession);
  h.receive(id, hello_from(name), kChannelSession);
  const auto challenge = only_message_to<JoinChallenge>(h, id);
  REQUIRE(challenge.has_value());
  h.clear();
  h.receive(id, JoinProof{h.proof(password, challenge->nonce)}, kChannelSession);
  return h.to(id);
}
bool got_welcome(const std::vector<Sent>& msgs) {
  return !msgs.empty() && std::holds_alternative<Welcome>(msgs[0].message);
}
SessionConfig kokiri_password() {
  SessionConfig config;
  config.join_password = "kokiri";
  return config;
}
}  // namespace

TEST_CASE("half join: a rejoin whose WELCOME was lost comes back with its first token and the old password") {
  for (const bool dropped : {false, true}) {   // the lost connection still in, or gone already
    CAPTURE(dropped);
    Harness h(kokiri_password());
    REQUIRE(got_welcome(password_join(h, 1, "Link", "kokiri", std::nullopt, kOtherPc)));
    REQUIRE(got_welcome(password_join(h, 2, "Zelda", "kokiri", std::nullopt, kHomePc)));
    const RejoinTokenBytes first = token_of(h, 2);
    h.session.set_join_password("deku-tree");
    // Two rejoins in a row are lost: the first's game only answers PING (it does before it has its WELCOME), the
    // second's has its WELCOME (a PING of its own) and is gone before anything says it has the token.
    for (const ConnectionId id : {9u, 10u, 11u}) {
      CAPTURE(id);
      h.now += 1'500'000;
      REQUIRE(got_welcome(password_join(h, id, "Zelda", "kokiri", first, kHomePc)));
      CHECK(h.session.player_number(id) == std::optional<std::uint8_t>{2});
      if (id == 9u) h.receive(id, Pong{h.now, h.now}, kChannelSession);
      if (id == 10u) h.receive(id, Ping{h.now}, kChannelSession);
      if (dropped && id != 11u) h.session.disconnected(id, h.now, {}, /*drop=*/true);
    }
    CHECK(h.session.stats().bad_password == 0);
    CHECK(h.session.old_password_count() == 3);   // (Link's; Zelda's first token and her newest, none of the lost)
    // A token nobody has is still refused, and so is her place to anyone who shows none.
    RejoinTokenBytes foreign = first;
    foreign[0] = static_cast<std::uint8_t>(foreign[0] ^ 1);
    CHECK(refused_reason(password_join(h, 20, "Saria", "kokiri", foreign, kHomePc)) == RefuseReason::bad_password);
    CHECK(refused_reason(password_join(h, 21, "Zelda", "kokiri", std::nullopt, kHomePc)) == RefuseReason::bad_password);
    // Her game is in: the first token is spent.
    got_in(h, 11);
    CHECK(h.session.old_password_count() == 2);
    h.now += 1'500'000;
    CHECK(refused_reason(password_join(h, 22, "Zelda", "kokiri", first, kHomePc)) == RefuseReason::bad_password);
    CHECK(refused_reason(password_join(h, 23, "Zelda", "deku-tree", first, kHomePc)) == RefuseReason::name_taken);
    REQUIRE(got_welcome(password_join(h, 24, "Zelda", "kokiri", token_of(h, 11), kHomePc)));
    // Left while half in: neither token is a way back.
    h.session.disconnected(24, h.now);
    CHECK(h.session.old_password_count() == 1);
  }
}

TEST_CASE("half join: the password changed while a rejoin is half in, both its tokens keep the old one") {
  for (const bool newest : {false, true}) {
    CAPTURE(newest);
    Harness h(kokiri_password());
    REQUIRE(got_welcome(password_join(h, 1, "Link", "kokiri", std::nullopt, kOtherPc)));
    REQUIRE(got_welcome(password_join(h, 2, "Zelda", "kokiri", std::nullopt, kHomePc)));
    h.now += 1'500'000;
    REQUIRE(got_welcome(password_join(h, 9, "Zelda", "kokiri", token_of(h, 2), kHomePc)));
    h.session.set_join_password("deku-tree");
    h.now += 1'500'000;
    REQUIRE(got_welcome(password_join(h, 10, "Zelda", "kokiri", token_of(h, newest ? 9 : 2), kHomePc)));
    got_in(h, 10);
    CHECK(h.session.old_password_count() == 2);
  }
}

TEST_CASE("half join: a player who dropped before the password changed keeps the old one, one who left does not") {
  for (const bool drop : {true, false}) {
    CAPTURE(drop);
    Harness h(kokiri_password());
    REQUIRE(got_welcome(password_join(h, 1, "Link", "kokiri", std::nullopt, kOtherPc)));
    REQUIRE(got_welcome(password_join(h, 2, "Zelda", "kokiri", std::nullopt, kHomePc)));
    h.session.disconnected(2, h.now, {}, drop);
    h.session.set_join_password("deku-tree");
    h.session.set_join_password("lost-woods");
    CHECK(h.session.old_password_count() == (drop ? 2u : 1u));
    const auto back = password_join(h, 9, "Zelda", "kokiri", token_of(h, 2), kHomePc);
    if (drop) {
      REQUIRE(got_welcome(back));
      CHECK(h.session.player_number(9) == std::optional<std::uint8_t>{2});
    } else {
      CHECK(refused_reason(back) == RefuseReason::bad_password);
    }
  }
}

// ---------------------------------------------------------------- objects

namespace {

ObjectId placed(std::uint64_t hash) { return ObjectId{ObjectKind::placed, 0, hash}; }

using OwnerEpoch = std::optional<std::pair<std::uint8_t, std::uint16_t>>;

OwnerEpoch owned(std::uint8_t owner, std::uint16_t epoch) {
  return std::make_pair(owner, epoch);
}

ObjectPresent present_in(const std::string& scene, std::vector<ObjectId> ids) {
  ObjectPresent p;
  p.scene = scene;
  for (const ObjectId& id : ids) p.objects.push_back({id, 0});
  return p;
}

ObjectState state_at(float x, std::int32_t life) {
  ObjectState s;
  s.time.server_time_us = 5;
  s.position = Vec3{x, 0, 0};
  s.life = ObjectLife{life, 12};
  return s;
}

template <typename T>
std::vector<T> messages_to(const Harness& h, ConnectionId id) {
  std::vector<T> out;
  for (const Sent& s : h.to(id)) {
    if (const auto* m = std::get_if<T>(&s.message)) out.push_back(*m);
  }
  return out;
}

// Three players in, nothing sent yet about objects.
struct ObjectHarness : Harness {
  ObjectHarness() {
    join(1, "Link");
    join(2, "Zelda");
    join(3, "Saria");
    clear();
  }
};

}  // namespace

TEST_CASE("the first game to report a placed object owns it, epoch 0") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  // Only player 1 is known to be in the Graveyard: only it is told.
  REQUIRE(h.sent.size() == 1);
  CHECK(h.sent[0].to == 1);
  CHECK(h.sent[0].channel == kChannelOwnership);
  CHECK(std::get<ObjectOwner>(h.sent[0].message) == ObjectOwner{placed(7), 1, 0, 0});

  // A second game reporting it is told the owner; the owner stays.
  h.clear();
  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  REQUIRE(h.sent.size() == 1);
  CHECK(h.sent[0].to == 2);
  CHECK(std::get<ObjectOwner>(h.sent[0].message) == ObjectOwner{placed(7), 1, 0, 0});
  // OBJECT_PRESENT itself is not relayed.
  CHECK(h.session.stats().relayed == 0);
}

// The owner hold after a (re)start (SessionConfig::owner_hold_us, stray
// 2026-11-12): B came back first and listed the Graveyard first, so it got
// every object A owned before; A's game aborted when its live actors all
// became copies at once.
struct HoldHarness : Harness {
  HoldHarness() : Harness({}, true) {
    join(1, "A");  // player 1 (the old owner, keep-number)
    join(2, "B");  // player 2
    clear();
  }
  void tick(std::uint64_t by) {
    now += by;
    session.tick(now);
    collect();
  }
};

TEST_CASE("after a start, objects get no owner until the hold ends, then the lowest player number") {
  HoldHarness h;
  h.receive(2, present_in("Graveyard", {placed(7), placed(8)}), kChannelOwnership);   // B lists first
  h.now += 20'000;
  h.receive(1, present_in("Graveyard", {placed(7), placed(8)}), kChannelOwnership);   // A, 20 ms later
  CHECK(messages_to<ObjectOwner>(h, 1).empty());   // nobody is told an owner yet
  CHECK(messages_to<ObjectOwner>(h, 2).empty());
  CHECK(h.session.object_owner(placed(7)) == owned(0, 0));
  h.tick(1'000'000);
  CHECK(h.session.object_owner(placed(7)) == owned(0, 0));   // still in the hold
  h.tick(1'000'000);                                          // 2 s after B's listing
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  CHECK(h.session.object_owner(placed(8)) == owned(1, 0));
  // Both games in the Graveyard are told, once, epoch 0: no owner change for anyone.
  for (ConnectionId id : {ConnectionId{1}, ConnectionId{2}}) {
    const auto told = messages_to<ObjectOwner>(h, id);
    REQUIRE(told.size() == 2);
    CHECK(told[0].owner == 1);
    CHECK(told[0].epoch == 0);
  }
  CHECK(h.session.stats().owners_held == 2);
  CHECK(h.session.stats().owner_changes == 0);
}

TEST_CASE("after the hold the old rule: the first game to list a new object owns it at once") {
  HoldHarness h;
  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.tick(2'000'000);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 0));   // B alone listed it: B's
  h.clear();
  h.receive(2, present_in("Graveyard", {placed(7), placed(9)}), kChannelOwnership);
  CHECK(h.session.object_owner(placed(9)) == owned(2, 0));   // listed after the hold: B's at once
  CHECK(messages_to<ObjectOwner>(h, 2) == std::vector<ObjectOwner>{{placed(9), 2, 0, 0}});
  h.clear();
  h.receive(1, present_in("Graveyard", {placed(7), placed(9)}), kChannelOwnership);
  CHECK(h.session.object_owner(placed(9)) == owned(2, 0));   // A only learns it
  CHECK(messages_to<ObjectOwner>(h, 1).size() == 2);
}

TEST_CASE("a held object nobody lists any more at the end of the hold is forgotten, then owned anew") {
  HoldHarness h;
  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {}), kChannelOwnership);   // B's game unloads it
  h.tick(2'000'000);
  CHECK_FALSE(h.session.object_owner(placed(7)).has_value());
  h.receive(1, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
}

TEST_CASE("fix-enemy-no-owner: an announce sent in the owner hold is kept, its sender owns it after the hold") {
  HoldHarness h;
  h.receive(1, present_in("Graveyard", {placed(9)}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {placed(9)}), kChannelOwnership);
  h.receive(2, ObjectSpawn{0, placed(9), "Enemy_Skulltula_Gold", 0, state_at(3, 1)}, kChannelOwnership);
  CHECK(h.session.stats().spawn_held == 1);
  CHECK(h.session.stats().object_refused == 0);
  CHECK(messages_to<ObjectSpawn>(h, 1).empty());
  h.tick(2'000'000);
  CHECK(h.session.object_owner(placed(9)) == owned(2, 0));  // the announcer, not the lowest number
  const auto spawns = messages_to<ObjectSpawn>(h, 1);
  REQUIRE(spawns.size() == 1);
  CHECK(spawns[0].id == placed(9));
  CHECK(spawns[0].player_number == 2);
  CHECK(spawns[0].actor == "Enemy_Skulltula_Gold");
  CHECK(messages_to<ObjectSpawn>(h, 2).empty());
}

TEST_CASE("owner_hold_us 0: the first game to list owns at once, as before the hold") {
  SessionConfig config;
  config.owner_hold_us = 0;
  Harness h(config, true);
  h.join(1, "A");
  h.join(2, "B");
  h.clear();
  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 0));
}

TEST_CASE("object samples go only from the owner of the current epoch, to its scene") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(3, present_in("Market", {}), kChannelOwnership);
  h.clear();

  h.receive(1, ObjectSample{0, placed(7), 0, state_at(1, 12)}, kChannelObjectSamples);
  REQUIRE(h.sent.size() == 1);  // not to 3, in the Market
  CHECK(h.sent[0].to == 2);
  CHECK(h.sent[0].channel == kChannelObjectSamples);
  CHECK(std::get<ObjectSample>(h.sent[0].message) ==
        ObjectSample{1, placed(7), 0, state_at(1, 12)});

  h.clear();
  h.receive(2, ObjectSample{0, placed(7), 0, state_at(2, 12)}, kChannelObjectSamples);  // not owner
  h.receive(1, ObjectSample{0, placed(7), 3, state_at(2, 12)}, kChannelObjectSamples);  // old epoch
  h.receive(1, ObjectSample{0, placed(8), 0, state_at(2, 12)}, kChannelObjectSamples);  // unknown
  CHECK(h.sent.empty());
  CHECK(h.session.stats().object_refused == 3);
  CHECK(h.session.stats().object_relayed == 1);
}

// design-boss-copies-0152 P5 (OBJECT_POSE).
namespace {
ObjectPose bones_of(ObjectId id, std::uint16_t epoch, std::uint64_t t, std::uint32_t sequence, std::size_t bones = 3) {
  ObjectPose p;
  p.id = id;
  p.epoch = epoch;
  p.time = {t, sequence};
  p.skeleton = 0x1234u << 9 | 237u;
  p.total = 237;
  for (std::size_t i = 0; i < bones; ++i) {
    PoseBone b;
    b.bone = static_cast<std::uint16_t>(i);
    b.rotation = std::uint32_t{0xDFF7FDFFu};
    b.translation = std::array<std::int16_t, 3>{1, 2, 3};
    b.scale = std::array<std::int16_t, 3>{8192, 8192, 8192};
    p.bones.push_back(b);
  }
  return p;
}
}  // namespace

TEST_CASE("object poses go only from the owner of the current epoch, to its scene, the late ones dropped") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(3, present_in("Market", {}), kChannelOwnership);
  h.clear();
  h.receive(1, bones_of(placed(7), 0, 5'000'000, 5), kChannelObjectSamples);
  REQUIRE(h.sent.size() == 1);  // not to 3, in the Market, nor back
  CHECK(h.sent[0].to == 2);
  CHECK(h.sent[0].channel == kChannelObjectSamples);
  auto expected = bones_of(placed(7), 0, 5'000'000, 5);
  expected.player_number = 1;
  CHECK(std::get<ObjectPose>(h.sent[0].message) == expected);
  h.clear();
  h.receive(1, bones_of(placed(7), 0, 4'967'000, 4), kChannelObjectSamples);  // late
  h.receive(2, bones_of(placed(7), 0, 5'100'000, 6), kChannelObjectSamples);  // not owner
  h.receive(1, bones_of(placed(7), 3, 5'100'000, 6), kChannelObjectSamples);  // another epoch
  h.receive(1, bones_of(placed(8), 0, 5'100'000, 6), kChannelObjectSamples);  // unknown
  CHECK(h.sent.empty());
  CHECK(h.session.stats().object_poses_relayed == 1);
}

TEST_CASE("object poses have a relay budget of their own, whole poses only, and leave the object samples' alone") {
  for (const std::size_t others : {std::size_t{1}, std::size_t{3}, std::size_t{15}}) {
    CAPTURE(others);
    SessionConfig config;
    config.owner_hold_us = 0;
    Harness h(config, true);
    for (ConnectionId id = 1; id <= others + 1; ++id) {
      h.join(id, "p" + std::to_string(id));
      h.receive(id, present_in("Graveyard", {placed(7)}), kChannelOwnership);
    }
    const auto owner = h.session.object_owner(placed(7));
    REQUIRE(owner.has_value());
    REQUIRE(owner->first == 1);
    h.clear();
    std::size_t bytes = 0, poses = 0, samples = 0;
    constexpr int kSends = 90;  // three seconds, 30 a second, all 237 bones whole: far over what our games send
    for (int i = 0; i < kSends; ++i) {
      h.now += 33'333;
      h.receive(1, ObjectSample{0, placed(7), owner->second, state_at(static_cast<std::uint32_t>(i + 1), 12)},
                kChannelObjectSamples);
      h.receive(1, bones_of(placed(7), owner->second, h.now, static_cast<std::uint32_t>(i + 1), 237), kChannelObjectSamples);
    }
    for (const auto& s : h.sent) {
      if (const auto* p = std::get_if<ObjectPose>(&s.message)) {
        CHECK(p->bones.size() == 237);
        ++poses;
        bytes += encode(*p)->size();
      }
      samples += std::holds_alternative<ObjectSample>(s.message) ? 1 : 0;
    }
    CHECK(samples == kSends * others);  // every one, whatever the poses took
    CHECK(poses > 0);
    CHECK(poses % others == 0);  // to all of them or to none
    // Three seconds of the rate, a quarter second's burst and one pose of debt.
    CHECK(static_cast<double>(bytes) <= 180'000.0 * 3.3 + 5'000.0 * static_cast<double>(others));
    CHECK((h.session.stats().object_poses_capped > 0) == (others >= 3));
  }
}

TEST_CASE("damage goes to the owner alone, whatever epoch the hitter knew") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.clear();

  const Damage hit{0, placed(7), 9, 2, static_cast<std::uint8_t>(DamageCause::sword), {1, 2, 3}};
  h.receive(2, hit, kChannelOwnership);
  REQUIRE(h.sent.size() == 1);
  CHECK(h.sent[0].to == 1);
  CHECK(h.sent[0].channel == kChannelOwnership);
  Damage expected = hit;
  expected.player_number = 2;
  CHECK(std::get<Damage>(h.sent[0].message) == expected);

  h.clear();
  h.receive(1, hit, kChannelOwnership);                                // from the owner itself
  h.receive(2, Damage{0, placed(8), 0, 2, 0, {}, {}}, kChannelOwnership);  // unknown object
  CHECK(h.sent.empty());
  CHECK(h.session.stats().damage_relayed == 1);
  CHECK(h.session.stats().damage_dropped == 2);
}

TEST_CASE("when the owner leaves, the next game takes it with epoch + 1 and the last sample") {
  ObjectHarness h;
  h.receive(3, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(1, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(3, ObjectSample{0, placed(7), 0, state_at(4, 6)}, kChannelObjectSamples);
  h.clear();

  h.session.disconnected(3, h.now);
  h.collect();
  CHECK(h.session.object_owner(placed(7)) == owned(1, 1));
  // Player 1 (the lowest) gets the left news, the last state, then the owner.
  const auto to1 = h.to(1);
  REQUIRE(to1.size() == 3);
  CHECK(std::holds_alternative<PlayerLeft>(to1[0].message));
  CHECK(std::get<HandoverState>(to1[1].message) ==
        HandoverState{3, placed(7), 1, state_at(4, 6)});
  CHECK(std::get<ObjectOwner>(to1[2].message) == ObjectOwner{placed(7), 1, 1, 0});
  CHECK(messages_to<ObjectOwner>(h, 2) == std::vector<ObjectOwner>{{placed(7), 1, 1, 0}});
  CHECK(messages_to<HandoverState>(h, 2).empty());

  // A sample of the old epoch is refused, even from the new owner.
  h.clear();
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(5, 6)}, kChannelObjectSamples);
  CHECK(h.sent.empty());
  h.receive(1, ObjectSample{0, placed(7), 1, state_at(5, 6)}, kChannelObjectSamples);
  CHECK(h.sent.size() == 1);
  CHECK(h.session.stats().owner_changes == 1);
}

TEST_CASE("unloading or leaving the scene hands it over, nobody left forgets it") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {placed(7), placed(8)}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.clear();

  // Player 1 unloads 7: player 2 takes it, with no state to pass (no sample yet).
  h.receive(1, present_in("Graveyard", {placed(8)}), kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  CHECK(messages_to<HandoverState>(h, 2).empty());
  CHECK(messages_to<ObjectOwner>(h, 2) == std::vector<ObjectOwner>{{placed(7), 2, 1, 0}});

  // Player 1 walks into the Market (the scene of its player sample): 8 had
  // nobody else, so it is forgotten.
  h.clear();
  PlayerSample walk;
  walk.time.server_time_us = 1;
  walk.scene = "Market";
  h.receive(1, walk, kChannelPlayerSamples);
  CHECK_FALSE(h.session.object_owner(placed(8)).has_value());
  CHECK(h.session.object_count() == 1);
  CHECK(messages_to<ObjectOwner>(h, 1).empty());
}

TEST_CASE("a removed enemy stays owned by nobody until no game has it, then is forgotten") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.clear();

  h.receive(1, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {1, 1, 1}}, kChannelOwnership);
  REQUIRE(h.sent.size() == 1);
  CHECK(h.sent[0].to == 2);
  CHECK(std::get<ObjectRemove>(h.sent[0].message) ==
        ObjectRemove{1, placed(7), 0, RemoveReason::dead, {1, 1, 1}});
  CHECK(h.session.object_owner(placed(7)) == owned(0, 0));

  // Player 2's copy, still listed, does not take it; damage to it goes nowhere.
  h.clear();
  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(2, Damage{0, placed(7), 0, 2, 0, {}, {}}, kChannelOwnership);
  CHECK(h.sent.empty());
  // Player 1 leaves the scene: a removed object is not handed over.
  h.receive(1, present_in("Market", {}), kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(0, 0));
  h.receive(2, present_in("Graveyard", {}), kChannelOwnership);
  CHECK(h.session.object_count() == 0);
}

TEST_CASE("the owner of a placed object may name its actor to the scene, nobody else may") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {placed(9)}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {}), kChannelOwnership);
  h.clear();
  ObjectSpawn spawn{0, placed(9), "Enemy_Skulltula_Gold", 0, state_at(3, 1)};
  h.receive(1, spawn, kChannelOwnership);
  REQUIRE(h.sent.size() == 1);
  CHECK(h.sent[0].to == 2);
  spawn.player_number = 1;
  CHECK(std::get<ObjectSpawn>(h.sent[0].message) == spawn);
  CHECK(h.session.object_owner(placed(9)) == owned(1, 0));  // unchanged
  // Not the owner, or an object nobody listed: refused.
  h.clear();
  h.receive(2, ObjectSpawn{0, placed(9), "Enemy_Skulltula_Gold", 0, state_at(3, 1)},
            kChannelOwnership);
  h.receive(1, ObjectSpawn{0, placed(8), "Enemy_Skulltula_Gold", 0, state_at(3, 1)},
            kChannelOwnership);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().object_refused == 2);
}

TEST_CASE("a made object belongs to its maker, it goes on every screen when the maker leaves") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {}), kChannelOwnership);
  h.clear();

  const ObjectId bomb{ObjectKind::made, 1, 1};
  ObjectSpawn spawn{0, bomb, "Item_Bomb", object_spawn::projectile, state_at(3, 1)};
  h.receive(1, spawn, kChannelOwnership);
  REQUIRE(h.sent.size() == 1);
  CHECK(h.sent[0].to == 2);
  spawn.player_number = 1;
  CHECK(std::get<ObjectSpawn>(h.sent[0].message) == spawn);
  CHECK(h.session.object_owner(bomb) == owned(1, 0));

  // Not twice, and not with another maker's number.
  h.clear();
  h.receive(1, ObjectSpawn{0, bomb, "Item_Bomb", 0, state_at(3, 1)}, kChannelOwnership);
  h.receive(2, ObjectSpawn{0, ObjectId{ObjectKind::made, 1, 2}, "Item_Bomb", 0, state_at(3, 1)},
            kChannelOwnership);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().object_refused == 2);
  // Player 2 listing it does not make it an owner when the maker goes.
  h.receive(2, present_in("Graveyard", {bomb}), kChannelOwnership);
  CHECK(h.sent.empty());

  h.session.disconnected(1, h.now);
  h.collect();
  const auto removes = messages_to<ObjectRemove>(h, 2);
  REQUIRE(removes.size() == 1);
  CHECK(removes[0] == ObjectRemove{1, bomb, 0, RemoveReason::gone, {3, 0, 0}});
  CHECK(h.session.object_count() == 0);
}

TEST_CASE("design-farore-puppet: a Farore's Wind point is relayed as set, replayed as settled, gone with its maker") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {}), kChannelOwnership);
  h.clear();
  const ObjectId point{ObjectKind::made, 1, 31};
  h.receive(1, ObjectSpawn{0, point, "FaroreWindWarpPoint", object_spawn::projectile, state_at(5, 0)},
            kChannelOwnership);
  // The first relay is as sent: just set (the watcher's copy plays the set flash).
  REQUIRE(messages_to<ObjectSpawn>(h, 2).size() == 1);
  CHECK(messages_to<ObjectSpawn>(h, 2)[0].flags == object_spawn::projectile);
  // A player entering later gets it settled (no flash); the stored flags are unchanged.
  h.clear();
  h.receive(3, present_in("Graveyard", {}), kChannelOwnership);
  REQUIRE(messages_to<ObjectSpawn>(h, 3).size() == 1);
  CHECK(messages_to<ObjectSpawn>(h, 3)[0].flags == (object_spawn::projectile | object_spawn::settled));
  CHECK(messages_to<ObjectSpawn>(h, 3)[0].player_number == 1);
  // Its maker leaves the scene: gone on every screen there, nobody else takes it.
  h.clear();
  h.receive(1, present_in("Kakariko", {}), kChannelOwnership);
  for (const ConnectionId to : {ConnectionId{2}, ConnectionId{3}}) {
    const auto removes = messages_to<ObjectRemove>(h, to);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == point);
    CHECK(removes[0].reason == RemoveReason::gone);
  }
  CHECK(h.session.object_count() == 0);
}

TEST_CASE("the maker's remove of a made object is relayed and forgets it") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {}), kChannelOwnership);
  const ObjectId arrow{ObjectKind::made, 1, 5};
  h.receive(1, ObjectSpawn{0, arrow, "NormalArrow", object_spawn::projectile, state_at(0, 1)},
            kChannelOwnership);
  h.clear();
  h.receive(1, ObjectRemove{0, arrow, 0, RemoveReason::hit, {}}, kChannelOwnership);
  REQUIRE(h.sent.size() == 1);
  CHECK(h.sent[0].to == 2);
  CHECK(h.session.object_count() == 0);
}

TEST_CASE("row 177: a shot sent back in another game goes to its maker, as DAMAGE cause reflected") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {}), kChannelOwnership);
  const ObjectId rock{ObjectKind::made, 1, 9};
  h.receive(1, ObjectSpawn{0, rock, "Octorok_Bullet", object_spawn::projectile, state_at(0, 1)},
            kChannelOwnership);
  h.clear();
  Damage back{0, rock, 0, 0, static_cast<std::uint8_t>(DamageCause::reflected), {1.0f, 2.0f, 3.0f}, {}};
  h.receive(2, back, kChannelOwnership);
  REQUIRE(h.sent.size() == 1);
  CHECK(h.sent[0].to == 1);
  const auto& got = std::get<Damage>(h.sent[0].message);
  CHECK(got.player_number == 2);
  CHECK(got.cause == static_cast<std::uint8_t>(DamageCause::reflected));
  CHECK(got.amount == 0);
  CHECK(h.session.stats().handover_asked == 0);  // a shot stays its maker's
}

TEST_CASE("handover state from a client is refused when the server did not ask for it") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.clear();
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 1)}, kChannelOwnership);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().object_refused == 1);
}

TEST_CASE("the object table has a size limit") {
  SessionConfig config;
  config.max_objects = 2;
  Harness h(config);
  h.join(1, "Link");
  h.clear();
  h.receive(1, present_in("Graveyard", {placed(1), placed(2), placed(3)}), kChannelOwnership);
  CHECK(h.session.object_count() == 2);
  CHECK(h.session.stats().object_table_full == 1);
}

TEST_CASE("objects are forgotten when the session empties") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.session.disconnected(1, h.now);
  h.session.disconnected(2, h.now);
  h.session.disconnected(3, h.now);
  CHECK(h.session.object_count() == 0);
}

// ---------------------------------------------------------------- field grass

namespace {

GrassCut cut_at(const std::string& scene, float x) {
  GrassCut c;
  c.scene = scene;
  c.position = Vec3{x, 20.0f, 3.0f};
  c.radius = 1.5f;
  c.flags = 1;
  const float nan = std::numeric_limits<float>::quiet_NaN();
  c.sweep = {Vec3{nan, nan, nan}, Vec3{nan, nan, nan}, Vec3{nan, nan, nan}};
  return c;
}

PlayerSample sample_in(const std::string& scene) {
  PlayerSample s;
  s.time.server_time_us = 1;
  s.scene = scene;
  return s;
}

GrassCut from(std::uint8_t player, GrassCut c) {
  c.player_number = player;
  return c;
}

}  // namespace

TEST_CASE("a grass cut goes to the players in its scene, once") {
  ObjectHarness h;
  h.receive(2, sample_in("HyruleField_Child"), kChannelPlayerSamples);
  h.receive(3, sample_in("Market"), kChannelPlayerSamples);
  h.receive(1, sample_in("HyruleField_Child"), kChannelPlayerSamples);
  h.clear();

  h.receive(1, cut_at("HyruleField_Child", 1), kChannelSession);
  CHECK(messages_to<GrassCut>(h, 1).empty());
  CHECK(messages_to<GrassCut>(h, 2) ==
        std::vector<GrassCut>{from(1, cut_at("HyruleField_Child", 1))});
  CHECK(messages_to<GrassCut>(h, 3).empty());
  CHECK(h.session.stats().grass_relayed == 1);

  // The same cut again, from the game that made it for player 1: not passed on.
  h.clear();
  h.receive(2, cut_at("HyruleField_Child", 1), kChannelSession);
  CHECK(messages_to<GrassCut>(h, 1).empty());
  CHECK(h.session.stats().grass_repeated == 1);
}

// fix-drops-own-number-rejoin-0153: the drop is its roller's, whoever says it again.
TEST_CASE("a sourced drop told again by another game reaches its maker who came back") {
  ObjectHarness h;
  h.receive(1, sample_in("Graveyard"), kChannelPlayerSamples);
  h.receive(2, sample_in("Graveyard"), kChannelPlayerSamples);
  h.receive(3, sample_in("Graveyard"), kChannelPlayerSamples);
  DropSpawn d{0, ObjectId{ObjectKind::made, 1, 1}, "Graveyard", "Obj_Rupee_Blue", {1.0f, 0.0f, 0.0f}, 5,
              drop_spawn::sourced};
  d.source = ObjectId{ObjectKind::placed, 0, 0x77};
  h.receive(1, d, kChannelOwnership);
  h.clear();
  d.flags = drop_spawn::sourced | drop_spawn::again;
  h.receive(2, d, kChannelOwnership);
  CHECK(messages_to<DropSpawn>(h, 1).size() == 1);
  CHECK(messages_to<DropSpawn>(h, 3).size() == 1);
  CHECK(h.session.stats().drop_source_withheld == 0);
  // Told again, a drop another game rolled for that source stays withheld.
  h.clear();
  d.id = ObjectId{ObjectKind::made, 2, 9};
  h.receive(2, d, kChannelOwnership);
  CHECK(messages_to<DropSpawn>(h, 1).empty());
  CHECK(h.session.stats().drop_source_withheld == 1);
}

TEST_CASE("a source's sourced drops come from its first game only (design-drop-owner-roll-0142 P1)") {
  ObjectHarness h;
  h.receive(1, sample_in("Graveyard"), kChannelPlayerSamples);
  h.receive(2, sample_in("Graveyard"), kChannelPlayerSamples);
  h.receive(3, sample_in("Graveyard"), kChannelPlayerSamples);
  h.clear();
  const ObjectId source{ObjectKind::placed, 0, 0x77};
  const auto drop = [&](std::uint64_t n, std::uint8_t flags) {
    DropSpawn d{0, ObjectId{ObjectKind::made, 1, n}, "Graveyard", "Obj_Rupee_Blue", {1.0f, 0.0f, 0.0f}, 5, flags};
    d.source = source;
    return d;
  };
  h.receive(1, drop(1, drop_spawn::sourced), kChannelOwnership);
  CHECK(messages_to<DropSpawn>(h, 3).size() == 1);
  // Another game's sourced drop for the same thing (a race): withheld.
  h.clear();
  DropSpawn other = drop(2, drop_spawn::sourced);
  other.id.maker = 2;
  h.receive(2, other, kChannelOwnership);
  CHECK(messages_to<DropSpawn>(h, 1).empty());
  CHECK(messages_to<DropSpawn>(h, 3).empty());
  CHECK(h.session.stats().drop_source_withheld == 1);
  // The roller's second drop for it, and anyone's unsourced drop: relayed.
  h.clear();
  h.receive(1, drop(3, drop_spawn::sourced), kChannelOwnership);
  CHECK(messages_to<DropSpawn>(h, 3).size() == 1);
  h.clear();
  DropSpawn plain = drop(4, 0);
  plain.id.maker = 2;
  h.receive(2, plain, kChannelOwnership);
  CHECK(messages_to<DropSpawn>(h, 3).size() == 1);
}

TEST_CASE("a player who enters a scene gets the grass cut there before") {
  ObjectHarness h;
  h.receive(1, sample_in("HyruleField_Child"), kChannelPlayerSamples);
  h.receive(1, cut_at("HyruleField_Child", 1), kChannelSession);
  h.receive(1, cut_at("HyruleField_Child", 2), kChannelSession);
  h.receive(1, sample_in("Market"), kChannelPlayerSamples);
  h.receive(1, cut_at("Market", 3), kChannelSession);
  h.clear();

  // Nobody was left in the field when player 1 went: its grass has grown back.
  h.receive(2, sample_in("HyruleField_Child"), kChannelPlayerSamples);
  CHECK(messages_to<GrassCut>(h, 2).empty());

  // The Market's cut is kept while player 1 is there.
  h.receive(3, sample_in("Market"), kChannelPlayerSamples);
  CHECK(messages_to<GrassCut>(h, 3) == std::vector<GrassCut>{from(1, cut_at("Market", 3))});
  CHECK(h.session.stats().grass_replayed == 1);

  // Player 2 cuts in the field; player 1 walks in and gets it, in order.
  h.receive(2, cut_at("HyruleField_Child", 4), kChannelSession);
  h.receive(2, cut_at("HyruleField_Child", 5), kChannelSession);
  h.clear();
  h.now += 4'000'000;  // past the server's hold on a scene just left
  h.receive(1, sample_in("HyruleField_Child"), kChannelPlayerSamples);
  CHECK(messages_to<GrassCut>(h, 1) ==
        std::vector<GrassCut>{from(2, cut_at("HyruleField_Child", 4)),
                              from(2, cut_at("HyruleField_Child", 5))});

  // A player who joins late gets them with its first sample there.
  h.join(4, "Ruto");
  h.clear();
  h.receive(4, sample_in("HyruleField_Child"), kChannelPlayerSamples);
  CHECK(messages_to<GrassCut>(h, 4).size() == 2);
}

TEST_CASE("the cuts of a scene end when its last player leaves or the list is full") {
  ObjectHarness h;
  h.receive(1, sample_in("HyruleField_Child"), kChannelPlayerSamples);
  h.receive(1, cut_at("HyruleField_Child", 1), kChannelSession);
  h.receive(2, sample_in("HyruleField_Child"), kChannelPlayerSamples);
  h.session.disconnected(1, h.now);  // player 2 still shows the cut
  h.receive(3, sample_in("HyruleField_Child"), kChannelPlayerSamples);
  CHECK(messages_to<GrassCut>(h, 3).size() == 1);
  h.session.disconnected(2, h.now);
  h.receive(3, sample_in("Market"), kChannelPlayerSamples);  // the field is empty
  h.clear();
  h.now += 4'000'000;  // past the server's hold on a scene just left
  h.receive(3, sample_in("HyruleField_Child"), kChannelPlayerSamples);
  CHECK(messages_to<GrassCut>(h, 3).empty());

  // Only the newest kMaxGrassCuts are kept.
  for (std::size_t i = 0; i < kMaxGrassCuts + 3; ++i) {
    h.now += 100'000;  // under the rate limit
    h.receive(3, cut_at("HyruleField_Child", 100.0f + static_cast<float>(i)), kChannelSession);
  }
  h.join(1, "Link");
  h.clear();
  h.receive(1, sample_in("HyruleField_Child"), kChannelPlayerSamples);
  const auto got = messages_to<GrassCut>(h, 1);
  REQUIRE(got.size() == kMaxGrassCuts);
  CHECK(got.front() == from(3, cut_at("HyruleField_Child", 103.0f)));
}

// ------------------------------------------------- shared world objects

namespace {

WorldBreak broke(const std::string& scene, std::uint64_t hash, std::uint8_t flags = 0) {
  WorldBreak b;
  b.scene = scene;
  b.hash = hash;
  b.position = Vec3{1.0f, 2.0f, 3.0f};
  b.flags = flags;
  return b;
}

WorldPlace rested(const std::string& scene, std::uint64_t hash, float x) {
  WorldPlace p;
  p.scene = scene;
  p.hash = hash;
  p.position = Vec3{x, 0.0f, 0.0f};
  return p;
}

WorldMove moved(const std::string& scene, std::uint64_t hash, float x) {
  WorldMove v;
  v.scene = scene;
  v.hash = hash;
  v.time_us = 5;
  v.position = Vec3{x, 0.0f, 0.0f};
  return v;
}

template <typename T>
T by(std::uint8_t player, T m) {
  m.player_number = player;
  return m;
}

}  // namespace

TEST_CASE("a break goes to the players in its scene once and to those who come later") {
  ObjectHarness h;
  h.receive(1, sample_in("Kakariko"), kChannelPlayerSamples);  // fix-spawn-grief-0144: from the sender's own scene
  h.receive(2, sample_in("Kakariko"), kChannelPlayerSamples);
  h.receive(3, sample_in("Market"), kChannelPlayerSamples);
  h.clear();

  h.receive(1, broke("Kakariko", 0x11), kChannelSession);
  CHECK(messages_to<WorldBreak>(h, 1).empty());
  CHECK(messages_to<WorldBreak>(h, 2) == std::vector<WorldBreak>{by(1, broke("Kakariko", 0x11))});
  CHECK(messages_to<WorldBreak>(h, 3).empty());
  CHECK(h.session.stats().world_relayed == 1);

  // Player 2's game saw its own copy break: the scene has it already.
  h.clear();
  h.receive(2, broke("Kakariko", 0x11), kChannelSession);
  CHECK(messages_to<WorldBreak>(h, 1).empty());
  CHECK(h.session.stats().world_repeated == 1);

  // Player 3 walks in and is told; so is a player who joins late.
  h.receive(1, broke("Kakariko", 0x22), kChannelSession);
  h.clear();
  h.receive(3, sample_in("Kakariko"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 3) == std::vector<WorldBreak>{by(1, broke("Kakariko", 0x11)),
                                                                by(1, broke("Kakariko", 0x22))});
  CHECK(h.session.stats().world_replayed == 2);
  h.join(4, "Ruto");
  h.clear();
  h.receive(4, sample_in("Kakariko"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 4).size() == 2);
}

TEST_CASE("design-sync-all-0152 SW: an event's time is passed on, and is 0 in what is kept for a later player") {
  ObjectHarness h;
  h.receive(1, sample_in("Kakariko"), kChannelPlayerSamples);
  h.receive(2, sample_in("Kakariko"), kChannelPlayerSamples);
  h.clear();
  WorldBreak pot = broke("Kakariko", 0x11), lock = broke("Kakariko", 0x22);
  lock.flags = world_break::kept;
  WorldHit hit;
  hit.scene = "Kakariko";
  hit.hash = 0x70;
  GrassCut cut = cut_at("Kakariko", 1);
  pot.time_us = lock.time_us = hit.time_us = cut.time_us = 77;
  h.receive(1, pot, kChannelSession);
  h.receive(1, lock, kChannelSession);
  h.receive(1, hit, kChannelSession);
  h.receive(1, cut, kChannelSession);
  const auto times = [&h](std::uint8_t to) {
    std::vector<std::uint64_t> t;
    for (const auto& m : messages_to<WorldBreak>(h, to)) t.push_back(m.time_us);
    for (const auto& m : messages_to<WorldHit>(h, to)) t.push_back(m.time_us);
    for (const auto& m : messages_to<GrassCut>(h, to)) t.push_back(m.time_us);
    return t;
  };
  CHECK(times(2) == std::vector<std::uint64_t>(4, 77));
  h.clear();
  h.receive(3, sample_in("Kakariko"), kChannelPlayerSamples);
  CHECK(times(3) == std::vector<std::uint64_t>(4, 0));
}

TEST_CASE("a late break from the scene just left is passed on there but does not take the player back") {
  ObjectHarness h;
  h.receive(1, sample_in("Kakariko"), kChannelPlayerSamples);
  h.receive(2, sample_in("Kakariko"), kChannelPlayerSamples);
  h.receive(3, sample_in("Market"), kChannelPlayerSamples);
  h.receive(1, broke("Kakariko", 0x11), kChannelSession);
  // Player 1 walks into the Market; a break its game made in Kakariko just
  // before arrives after the new scene's sample.
  h.receive(1, sample_in("Market"), kChannelPlayerSamples);
  h.clear();
  h.receive(1, broke("Kakariko", 0x22), kChannelSession);
  CHECK(messages_to<WorldBreak>(h, 2) == std::vector<WorldBreak>{by(1, broke("Kakariko", 0x22))});
  CHECK(messages_to<WorldBreak>(h, 3).empty());
  // Still in the Market: a break there reaches player 3.
  h.clear();
  h.receive(1, broke("Market", 0x33), kChannelSession);
  CHECK(messages_to<WorldBreak>(h, 3) == std::vector<WorldBreak>{by(1, broke("Market", 0x33))});
  CHECK(messages_to<WorldBreak>(h, 2).empty());
  // And a real walk back to Kakariko is taken at once, with what is kept there.
  h.clear();
  h.receive(1, sample_in("Kakariko"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 1).size() == 2);
}

TEST_CASE("a late cut or break never takes the player back to the scene it left") {
  // No break or cut from player 1 before: nothing primes the scene it is in.
  ObjectHarness h;
  h.receive(1, sample_in("Kakariko"), kChannelPlayerSamples);
  h.receive(2, sample_in("Kakariko"), kChannelPlayerSamples);
  h.receive(3, sample_in("Market"), kChannelPlayerSamples);
  h.receive(1, sample_in("Market"), kChannelPlayerSamples);
  h.clear();
  // Made in Kakariko just before the walk, arriving after the Market sample.
  h.receive(1, cut_at("Kakariko", 1), kChannelSession);
  h.receive(1, broke("Kakariko", 0x22), kChannelSession);
  CHECK(messages_to<GrassCut>(h, 2) == std::vector<GrassCut>{from(1, cut_at("Kakariko", 1))});
  CHECK(messages_to<WorldBreak>(h, 2) == std::vector<WorldBreak>{by(1, broke("Kakariko", 0x22))});
  h.receive(1, sample_in("Market"), kChannelPlayerSamples);
  CHECK(h.session.stats().stale_scenes == 0);
  // Player 1 is in the Market: a break there by player 3 reaches it.
  h.clear();
  h.receive(3, broke("Market", 0x33), kChannelSession);
  CHECK(messages_to<WorldBreak>(h, 1) == std::vector<WorldBreak>{by(3, broke("Market", 0x33))});
  CHECK(messages_to<WorldBreak>(h, 2).empty());
}

TEST_CASE("a late cut or break for a scene nobody is in is not kept") {
  ObjectHarness h;
  h.receive(1, sample_in("Kakariko"), kChannelPlayerSamples);
  h.receive(1, sample_in("Market"), kChannelPlayerSamples);  // Kakariko is empty
  h.receive(1, cut_at("Kakariko", 1), kChannelSession);
  h.receive(1, broke("Kakariko", 0x22), kChannelSession);
  CHECK(h.session.stats().world_unkept == 2);
  h.clear();
  h.receive(2, sample_in("Kakariko"), kChannelPlayerSamples);
  CHECK(messages_to<GrassCut>(h, 2).empty());
  CHECK(messages_to<WorldBreak>(h, 2).empty());
}

TEST_CASE("a break that the game put back is forgotten") {
  ObjectHarness h;
  h.receive(1, sample_in("Kakariko"), kChannelPlayerSamples);  // fix-spawn-grief-0144: from the sender's own scene
  h.receive(2, sample_in("Kakariko"), kChannelPlayerSamples);
  h.receive(1, broke("Kakariko", 0x11), kChannelSession);
  h.clear();
  // Nothing to forget for this one: not passed on.
  h.receive(1, broke("Kakariko", 0x99, world_break::restored), kChannelSession);
  CHECK(messages_to<WorldBreak>(h, 2).empty());
  h.receive(1, broke("Kakariko", 0x11, world_break::restored), kChannelSession);
  CHECK(messages_to<WorldBreak>(h, 2) ==
        std::vector<WorldBreak>{by(1, broke("Kakariko", 0x11, world_break::restored))});
  h.clear();
  h.receive(3, sample_in("Kakariko"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 3).empty());
}

TEST_CASE("a lock's break is kept when the scene empties, and a second player's is passed on") {
  ObjectHarness h;
  h.receive(1, sample_in("WaterTemple"), kChannelPlayerSamples);
  h.receive(2, sample_in("WaterTemple"), kChannelPlayerSamples);
  h.clear();
  h.receive(1, broke("WaterTemple", 0x11, world_break::kept), kChannelSession);
  CHECK(messages_to<WorldBreak>(h, 2) ==
        std::vector<WorldBreak>{by(1, broke("WaterTemple", 0x11, world_break::kept))});
  // Player 2 opened the same lock at once: the others hear it (one key goes back).
  h.clear();
  h.receive(2, broke("WaterTemple", 0x11, world_break::kept), kChannelSession);
  CHECK(messages_to<WorldBreak>(h, 1) ==
        std::vector<WorldBreak>{by(2, broke("WaterTemple", 0x11, world_break::kept))});
  CHECK(h.session.stats().world_repeated == 1);
  // A pot broken there too. Both leave: the pot is forgotten, the lock is not.
  h.receive(1, broke("WaterTemple", 0x22), kChannelSession);
  h.receive(1, sample_in("LakeHylia"), kChannelPlayerSamples);
  h.receive(2, sample_in("LakeHylia"), kChannelPlayerSamples);
  h.clear();
  h.receive(3, sample_in("WaterTemple"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 3) ==
        std::vector<WorldBreak>{by(1, broke("WaterTemple", 0x11, world_break::kept))});
  // A late joiner who comes in gets it too.
  h.join(4, "Ruto");
  h.clear();
  h.receive(4, sample_in("WaterTemple"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 4).size() == 1);
}

TEST_CASE("kept breaks are forgotten on a host save load and are capped in all") {
  coop::server::WorldStore store;
  CHECK(store.on_break(broke("WaterTemple", 0x11, world_break::kept)));
  CHECK(store.on_break(broke("WaterTemple", 0x22)));
  store.forget("WaterTemple");
  CHECK(store.breaks("WaterTemple") == 1);  // the lock stays when the scene empties
  store.forget_kept();                      // host-save's FLAG_RESET: as the save has it
  CHECK(store.breaks("WaterTemple") == 0);
  CHECK(store.replay("WaterTemple").empty());
  // At most kMaxWorldKept a scene and kMaxWorldKeptTotal in all, whatever the scene names.
  std::size_t taken = 0;
  for (std::uint64_t s = 0; s < 20; ++s) {
    for (std::uint64_t h = 1; h <= 300; ++h) {
      taken += store.on_break(broke("Scene" + std::to_string(s), h, world_break::kept)) ? 1 : 0;
    }
  }
  CHECK(taken == kMaxWorldKeptTotal);
  CHECK(store.breaks("Scene0") == kMaxWorldKept);
  store.forget_kept();
  CHECK(store.on_break(broke("Scene19", 1, world_break::kept)));
}

TEST_CASE("moves are passed on, the last rest place is kept for those who come later") {
  ObjectHarness h;
  h.receive(1, sample_in("ForestTemple"), kChannelPlayerSamples);
  h.receive(2, sample_in("ForestTemple"), kChannelPlayerSamples);
  h.receive(3, sample_in("Market"), kChannelPlayerSamples);
  h.clear();

  h.receive(1, moved("ForestTemple", 0x50, 1.0f), kChannelObjectSamples);
  CHECK(messages_to<WorldMove>(h, 2) ==
        std::vector<WorldMove>{by(1, moved("ForestTemple", 0x50, 1.0f))});
  CHECK(messages_to<WorldMove>(h, 3).empty());
  // A move for a scene the sender is not in is dropped.
  h.clear();
  h.receive(1, moved("Market", 0x50, 1.0f), kChannelObjectSamples);
  CHECK(messages_to<WorldMove>(h, 3).empty());

  h.receive(1, rested("ForestTemple", 0x50, 2.0f), kChannelSession);
  h.receive(1, rested("ForestTemple", 0x50, 4.0f), kChannelSession);
  CHECK(messages_to<WorldPlace>(h, 2).size() == 2);
  h.clear();
  h.receive(3, sample_in("ForestTemple"), kChannelPlayerSamples);
  CHECK(messages_to<WorldPlace>(h, 3) ==
        std::vector<WorldPlace>{by(1, rested("ForestTemple", 0x50, 4.0f))});
  CHECK(messages_to<WorldMove>(h, 3).empty());

  // A broken object rests nowhere.
  h.receive(2, broke("ForestTemple", 0x50), kChannelSession);
  h.join(4, "Ruto");
  h.clear();
  h.receive(4, sample_in("ForestTemple"), kChannelPlayerSamples);
  CHECK(messages_to<WorldPlace>(h, 4).empty());
  CHECK(messages_to<WorldBreak>(h, 4).size() == 1);
}

TEST_CASE("the breaks and places of a scene end when its last player leaves") {
  ObjectHarness h;
  h.receive(1, sample_in("Kakariko"), kChannelPlayerSamples);
  h.receive(1, broke("Kakariko", 0x11), kChannelSession);
  h.receive(1, rested("Kakariko", 0x12, 1.0f), kChannelSession);
  h.receive(2, sample_in("Kakariko"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 2).size() == 1);
  CHECK(messages_to<WorldPlace>(h, 2).size() == 1);
  h.receive(1, sample_in("Market"), kChannelPlayerSamples);  // player 2 still has them
  h.receive(3, sample_in("Kakariko"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 3).size() == 1);
  h.session.disconnected(2, h.now);
  h.receive(3, sample_in("Market"), kChannelPlayerSamples);  // Kakariko is empty
  h.clear();
  h.receive(3, sample_in("Kakariko"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 3).empty());
  CHECK(messages_to<WorldPlace>(h, 3).empty());
}

TEST_CASE("fix-gold-twin-look-sync-0144: a gold twin's break is kept while anyone is in, for a return, a joiner and a rejoin") {
  // The server knows no actor names: a randomizer gold twin's break is a pot's (flags 0, not kept), so it lasts
  // exactly until the scene's last player leaves ("the area resets"); each game then breaks its twin by life 0.
  constexpr std::uint64_t kTwin = 0x5eed0001;
  ObjectHarness h;
  h.receive(1, sample_in("Kakariko"), kChannelPlayerSamples);
  h.receive(2, sample_in("Kakariko"), kChannelPlayerSamples);
  h.clear();
  h.receive(1, broke("Kakariko", kTwin), kChannelSession);
  CHECK(messages_to<WorldBreak>(h, 2).size() == 1);  // live, once
  // The breaker goes and comes back while player 2 stays: its respawned twin is broken again.
  h.receive(1, sample_in("Market"), kChannelPlayerSamples);
  h.clear();
  h.receive(1, sample_in("Kakariko"), kChannelPlayerSamples);
  REQUIRE(messages_to<WorldBreak>(h, 1).size() == 1);
  CHECK(messages_to<WorldBreak>(h, 1)[0].hash == kTwin);
  // A late joiner, and player 2 rejoining (player 1 still there): both get it.
  h.clear();
  h.receive(3, sample_in("Kakariko"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 3).size() == 1);
  h.session.disconnected(2, h.now);
  h.join(2, "Zelda");
  h.clear();
  h.receive(2, sample_in("Kakariko"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 2).size() == 1);
  // Everyone leaves: the area resets, the twin is whole for the next one in.
  for (std::uint8_t p : {1, 2, 3}) {
    h.receive(p, sample_in("Market"), kChannelPlayerSamples);
  }
  h.clear();
  h.receive(1, sample_in("Kakariko"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 1).empty());
}

TEST_CASE("sword hits on a sign are passed on and the last four kept for those who come later") {
  ObjectHarness h;
  h.receive(1, sample_in("Kakariko"), kChannelPlayerSamples);  // fix-spawn-grief-0144: from the sender's own scene
  h.receive(2, sample_in("Kakariko"), kChannelPlayerSamples);
  h.clear();
  WorldHit hit;
  hit.scene = "Kakariko";
  hit.hash = 0x70;
  for (int i = 0; i < 6; ++i) {
    hit.at = Vec3{static_cast<float>(i), 1.0f, 2.0f};
    h.receive(1, hit, kChannelSession);
  }
  CHECK(messages_to<WorldHit>(h, 2).size() == 6);
  CHECK(messages_to<WorldHit>(h, 1).empty());
  h.clear();
  h.receive(3, sample_in("Kakariko"), kChannelPlayerSamples);
  const auto got = messages_to<WorldHit>(h, 3);
  REQUIRE(got.size() == kMaxWorldHitsPerObject);
  CHECK(got.front().at[0] == 2.0f);
  CHECK(got.front().player_number == 1);
}

TEST_CASE("a sign's cut words are passed on and the latest kept for those who come later") {
  ObjectHarness h;
  h.receive(1, sample_in("Kakariko"), kChannelPlayerSamples);  // fix-spawn-grief-0144: from the sender's own scene
  h.receive(2, sample_in("Kakariko"), kChannelPlayerSamples);
  h.clear();
  SignCut cut;
  cut.scene = "Kakariko";
  cut.hash = 0x70;
  cut.words = {{(4ull << 32) | 0x18, 1}};
  h.receive(1, cut, kChannelSession);
  cut.words = {{(4ull << 32) | 0x18, 2}, {(4ull << 32) | 0x20, 3}};
  h.receive(1, cut, kChannelSession);
  CHECK(messages_to<SignCut>(h, 2).size() == 2);
  CHECK(messages_to<SignCut>(h, 1).empty());
  h.clear();
  h.receive(3, sample_in("Kakariko"), kChannelPlayerSamples);
  const auto got = messages_to<SignCut>(h, 3);
  REQUIRE(got.size() == 1);
  CHECK(got.front().words.size() == 2);
  CHECK(got.front().player_number == 1);
}
// ------------------------------------------------------ ownership rules
// docs/objects.md "Enemies": the distance rule, the fight lock, groups, the
// hand-over that carries the state, and what a player entering a scene gets.

namespace {

constexpr std::uint64_t kSecond = 1'000'000;

PlayerSample standing(const std::string& scene, float x) {
  PlayerSample s;
  s.time.server_time_us = 1;
  s.scene = scene;
  s.position = Vec3{x, 0, 0};
  return s;
}

SessionConfig quiet_config() {
  SessionConfig config;
  // The clock runs for a minute in these tests with nobody answering PINGs.
  config.silence_timeout_us = 1'000'000 * kSecond;
  config.ping_interval_us = 1'000'000 * kSecond;
  config.position_stale_us = 1'000'000 * kSecond;
  config.boss_turn_us = 0;  // boss turns have their own cases
  // design-boss-owner-model-0144 P1a: the cases written before one owner per boss read the old model (the key's way
  // back); the one-owner cases turn it on.
  config.boss_one_owner = false;
  config.boss_parts_follow_root = false;  // (P4: the same)
  return config;
}

// Players 1 and 2 in the Field, both with enemy 7 loaded. Player 1 owns it
// and has said it stands at x = 0 with life 12.
// design-boss-owner-model-0144 P3: the way back (boss_stun_to_owner off): a stun by a copy hands the boss to the
// stunner, as before P3. The tests of that hand-over run with it.
SessionConfig stun_handover(SessionConfig config) {
  config.boss_stun_to_owner = false;
  config.boss_steered_stun_stays = false;  // design-boss-sync-plus-0151 E1: its way back too
  return config;
}

struct OwnerHarness : Harness {
  explicit OwnerHarness(SessionConfig config = quiet_config()) : Harness(std::move(config)) {
    join(1, "Link");
    join(2, "Zelda");
    receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
    receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
    receive(1, ObjectSample{0, placed(7), 0, state_at(0, 12)}, kChannelObjectSamples);
    clear();
  }

  void stand(ConnectionId id, float x) {
    receive(id, standing("Field", x), kChannelPlayerSamples);
  }

  std::size_t asks() const { return messages_to<HandoverAsk>(*this, 1).size(); }

  // The owner at `owner_x` and the other player at `other_x`, 4 s long:
  // whether the server asked the owner to let go.
  static bool moves(float owner_x, float other_x) {
    OwnerHarness h;
    h.stand(1, owner_x);
    h.stand(2, other_x);
    h.run(4 * kSecond);
    return h.asks() == 1;
  }
};

}  // namespace

TEST_CASE("out of a fight an enemy goes to the player near it after 3 s, with its state") {
  OwnerHarness h;
  h.stand(1, 50);
  h.stand(2, 5);
  h.clear();
  h.run(2'750'000);
  CHECK(h.asks() == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  h.run(500'000);
  REQUIRE(h.asks() == 1);
  CHECK(messages_to<HandoverAsk>(h, 1)[0] == HandoverAsk{placed(7), 0, 2});
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));  // not before the answer

  // The owner's samples still go out while it is asked.
  h.clear();
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(1, 12)}, kChannelObjectSamples);
  CHECK(messages_to<ObjectSample>(h, 2).size() == 1);

  h.clear();
  h.receive(1, HandoverState{0, placed(7), 0, state_at(2, 9)}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  const auto to2 = h.to(2);
  REQUIRE(to2.size() == 2);  // the state first, then the news
  CHECK(std::get<HandoverState>(to2[0].message) == HandoverState{1, placed(7), 1, state_at(2, 9)});
  CHECK(std::get<ObjectOwner>(to2[1].message) == ObjectOwner{placed(7), 2, 1, 0});
  CHECK(messages_to<ObjectOwner>(h, 1) == std::vector<ObjectOwner>{{placed(7), 2, 1, 0}});
  CHECK(messages_to<HandoverState>(h, 1).empty());

  // A late sample from the old owner, or one with the old epoch, is dropped.
  h.clear();
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(3, 9)}, kChannelObjectSamples);
  h.receive(1, ObjectSample{0, placed(7), 1, state_at(3, 9)}, kChannelObjectSamples);
  h.receive(2, ObjectSample{0, placed(7), 0, state_at(3, 9)}, kChannelObjectSamples);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().object_refused == 3);
  h.receive(2, ObjectSample{0, placed(7), 1, state_at(3, 9)}, kChannelObjectSamples);
  CHECK(messages_to<ObjectSample>(h, 1).size() == 1);

  // It does not go straight back: not to the player who just gave it up for
  // handover_back_us (15 s, report 37), though 5 s + 3 s would allow another.
  h.stand(1, 5);
  h.stand(2, 50);
  h.clear();
  h.run(9 * kSecond);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  CHECK(h.session.stats().handover_back_held > 0);
  h.run(8 * kSecond);
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(7), 1, 1}});
}

TEST_CASE("the distance rule: within 30 m, 10 m nearer, the owner far or the other close") {
  CHECK(OwnerHarness::moves(50, 5));       // the plain case
  CHECK(OwnerHarness::moves(45, 28));      // owner over 40 m: 30 m is near enough
  CHECK(OwnerHarness::moves(34, 5));       // issue 101: owner 34 m off, the other chased
  CHECK_FALSE(OwnerHarness::moves(12, 5));   // only 7 m nearer
  CHECK_FALSE(OwnerHarness::moves(35, 24));  // owner within 40 m, the other not within 20 m
  CHECK_FALSE(OwnerHarness::moves(100, 31)); // nobody within 30 m
  CHECK_FALSE(OwnerHarness::moves(5, 50));   // the owner is the near one
}

TEST_CASE("a player who walks off again before the 3 s are over does not get it") {
  OwnerHarness h;
  h.stand(1, 50);
  h.stand(2, 5);
  h.run(2 * kSecond);
  h.stand(2, 45);
  h.run(kSecond);
  h.stand(2, 5);
  h.run(2 * kSecond);  // near again, but the 3 s start over
  CHECK(h.asks() == 0);
  h.run(1'500'000);
  CHECK(h.asks() == 1);
}

TEST_CASE("an owner that does not answer: it moves after 500 ms with the last relayed sample") {
  OwnerHarness h;
  h.stand(1, 50);
  h.stand(2, 5);
  h.run(3'250'000);
  REQUIRE(h.asks() == 1);
  h.clear();
  h.run(250'000);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  h.run(250'000);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  CHECK(h.session.stats().handover_unanswered == 1);
  CHECK(messages_to<HandoverState>(h, 2) ==
        std::vector<HandoverState>{{1, placed(7), 1, state_at(0, 12)}});
  // The answer, when it comes after all, is refused.
  h.receive(1, HandoverState{0, placed(7), 0, state_at(2, 9)}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
}

TEST_CASE("a hand-over is called off when the player it was for leaves the scene") {
  OwnerHarness h;
  h.stand(1, 50);
  h.stand(2, 5);
  h.run(3'250'000);
  REQUIRE(h.asks() == 1);
  h.receive(2, standing("Kakariko", 0), kChannelPlayerSamples);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(2, 9)}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
}

TEST_CASE("a fight keeps an enemy with its owner for 12 s after the last sign of it") {
  OwnerHarness h;
  h.stand(1, 50);
  h.stand(2, 5);
  SUBCASE("its life changed") {
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
  }
  SUBCASE("its owner says it is fighting") {
    ObjectPresent p = present_in("Field", {placed(7)});
    p.objects[0].flags = object_presence::in_fight;
    h.receive(1, p, kChannelOwnership);
  }
  SUBCASE("its owner's sample says so") {
    ObjectState s = state_at(0, 12);
    s.state = object_state::in_fight;
    h.receive(1, ObjectSample{0, placed(7), 0, s}, kChannelObjectSamples);
  }
  CHECK(h.session.object_in_fight(placed(7), h.now));
  h.run(11'500'000);
  CHECK(h.asks() == 0);
  CHECK(h.session.object_in_fight(placed(7), h.now));
  h.run(kSecond);
  CHECK_FALSE(h.session.object_in_fight(placed(7), h.now));
  h.run(3 * kSecond);  // the fight is over: the 3 s of the distance rule
  CHECK(h.asks() == 1);
}

TEST_CASE("another player's fight flags do not start a fight") {
  OwnerHarness h;
  ObjectPresent p = present_in("Field", {placed(7)});
  p.objects[0].flags = object_presence::in_fight | object_presence::targeting;
  h.receive(2, p, kChannelOwnership);
  CHECK_FALSE(h.session.object_in_fight(placed(7), h.now));
}

SessionConfig hit_handover_config() {  // the boss rule before gohma-sync
  SessionConfig config = quiet_config();
  config.boss_hit_handover = true;
  config.boss_near_hold_us = 4'000'000;
  return config;
}

SessionConfig near_config() {  // the near-player rule, off by default since gohma-sync
  SessionConfig config = quiet_config();
  config.boss_near_hold_us = 4'000'000;
  return config;
}

TEST_CASE("a boss stays in its fight for 60 s") {
  SessionConfig config = quiet_config();
  config.boss_near_hold_us = 0;  // the near-player rule below is its own case
  OwnerHarness h(config);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  CHECK(h.session.object_group(placed(7)) == 0u);  // alone: no group
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
  h.stand(1, 50);
  h.stand(2, 5);
  h.run(59 * kSecond);
  CHECK(h.session.object_in_fight(placed(7), h.now));
  CHECK(h.asks() == 0);
  h.run(2 * kSecond);
  CHECK_FALSE(h.session.object_in_fight(placed(7), h.now));
}

TEST_CASE("issue 150: a boss goes to the player who hurt it, at most every 8 s") {
  OwnerHarness h(hit_handover_config());
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 4);  // both in the boss room, a few metres apart
  h.stand(2, 6);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);
  const auto to1 = h.to(1);
  REQUIRE(to1.size() == 2);  // the hit first, then the ask
  CHECK(std::get<Damage>(to1[0].message).amount == 1);
  CHECK(std::get<HandoverAsk>(to1[1].message) == HandoverAsk{placed(7), 0, 2});
  CHECK(h.session.stats().boss_to_hitter == 1);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  // Player 1 hits back at once: the hit goes to player 2, the boss stays there.
  h.clear();
  h.receive(1, Damage{0, placed(7), 1, 1, 1, {}, {}}, kChannelOwnership);
  CHECK(messages_to<Damage>(h, 2).size() == 1);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  // 8 s after the change, player 1's hit takes it back.
  h.run(8 * kSecond);
  h.clear();
  h.receive(1, Damage{0, placed(7), 1, 1, 1, {}, {}}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(7), 1, 1}});
  CHECK(h.session.stats().boss_to_hitter == 2);
}

TEST_CASE("issue 150: two players hitting in turn do not bounce the boss") {
  OwnerHarness h(hit_handover_config());
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 4);
  h.stand(2, 6);
  // 45 s of turns: the owner hits (its life falls in its samples), 1 s later
  // player 2 hits, 2 s after that the owner again; the boss stays.
  std::int32_t life = 100;  // enough for every round's two hits
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, life)}, kChannelObjectSamples);
  for (int round = 0; round < 15; ++round) {
    --life;
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, life)}, kChannelObjectSamples);
    h.run(kSecond);
    h.receive(2, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);
    h.run(250'000);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, --life)}, kChannelObjectSamples);  // 2's hit taken
    h.run(1'750'000);  // the owner's next own hit is well past the hit window
  }
  CHECK(h.session.stats().boss_to_hitter == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  // The owner stops hitting: 6 s later player 2's hit takes it.
  h.run(6 * kSecond);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(h.session.stats().boss_to_hitter == 1);
}

TEST_CASE("issue 150: a hit on a boss's part asks for the boss, plain enemies keep the distance rule") {
  OwnerHarness h(hit_handover_config());
  h.receive(1, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
  h.receive(2, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}, {placed(8), placed(7), 0}}},
            kChannelOwnership);
  h.stand(1, 4);
  h.stand(2, 6);
  h.clear();
  h.receive(2, Damage{0, placed(8), 0, 1, 1, {}, {}}, kChannelOwnership);  // the part (an egg)
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});

  OwnerHarness plain;  // no boss: two players near it, no move on a hit
  plain.stand(1, 4);
  plain.stand(2, 6);
  plain.clear();
  plain.receive(2, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);
  CHECK(plain.asks() == 0);
  CHECK(plain.session.stats().boss_to_hitter == 0);

  SessionConfig off = hit_handover_config();  // the switch
  off.boss_hitter_cooldown_us = 0;
  OwnerHarness h0(off);
  h0.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h0.stand(1, 4);
  h0.stand(2, 6);
  h0.clear();
  h0.receive(2, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);
  CHECK(h0.asks() == 0);
}

TEST_CASE("issue 150: a boss in its fight goes to the player clearly nearer it, held 4 s") {
  OwnerHarness h(near_config());
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // a fight
  REQUIRE(h.session.object_in_fight(placed(7), h.now));
  h.stand(1, 12);  // the owner by the wall
  h.stand(2, 3);   // player 2 at the boss
  h.clear();
  // That life drop was the owner's own hit: 6 s of hold first.
  h.run(6 * kSecond);
  CHECK(h.asks() == 0);
  h.run(3 * kSecond + 500'000);
  CHECK(h.asks() == 0);
  h.run(kSecond);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(h.session.stats().boss_to_near == 1);
}

TEST_CASE("issue 150: after a near-player move the boss stays 8 s, then needs the 4 m margin again") {
  // Handed to player 2 by the near rule.
  auto handed = [](OwnerHarness& h) {
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
    h.stand(1, 12);
    h.stand(2, 3);
    h.run(10 * kSecond + 500'000);
    REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 11)}, kChannelOwnership);
    REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
    h.clear();
  };
  {  // the players swap places: not back before 8 s + 4 s held
    OwnerHarness h(near_config());
    handed(h);
    h.stand(1, 1);
    h.stand(2, 12);
    h.run(7 * kSecond + 500'000);
    CHECK(messages_to<HandoverAsk>(h, 2).empty());
    h.run(4 * kSecond);
    CHECK(messages_to<HandoverAsk>(h, 2).empty());
    h.run(kSecond);
    CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(7), 1, 1}});
  }
  {  // player 1 comes back, but only 3 m nearer than the new owner: it stays
    OwnerHarness h(near_config());
    handed(h);
    h.stand(1, 1);
    h.stand(2, 4);
    h.run(20 * kSecond);
    CHECK(messages_to<HandoverAsk>(h, 2).empty());
    CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  }
}

TEST_CASE("issue 150: no near-player move when both stand close, one is too far, or the owner hits it") {
  {  // 2 is nearer, but not by 4 m
    OwnerHarness h(near_config());
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
    h.stand(1, 6);
    h.stand(2, 3);
    h.run(10 * kSecond);
    CHECK(h.asks() == 0);
  }
  {  // 2 is over 15 m from it
    OwnerHarness h(near_config());
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
    h.stand(1, 40);
    h.stand(2, 20);
    h.run(10 * kSecond);
    CHECK(h.asks() == 0);
  }
  {  // the owner keeps hitting it (its life falls in its samples)
    OwnerHarness h(near_config());
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.stand(1, 12);
    h.stand(2, 3);
    std::int32_t life = 40;
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, life)}, kChannelObjectSamples);
    for (int i = 0; i < 5; ++i) {
      h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, --life)}, kChannelObjectSamples);
      h.run(2 * kSecond);
    }
    CHECK(h.asks() == 0);
  }
  {  // the switch
    SessionConfig off = near_config();
    off.boss_near_hold_us = 0;
    OwnerHarness h(off);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
    h.stand(1, 12);
    h.stand(2, 3);
    h.run(10 * kSecond);
    CHECK(h.asks() == 0);
  }
}

SessionConfig turn_config() {  // boss turns, as by default
  SessionConfig config = quiet_config();
  config.boss_turn_us = 20 * kSecond;  // (these cases count 20 s turns; the default is every attack, its own case)
  return config;
}

// boss-turns-older-0119: a game that takes boss turns lists its boss with object_presence::takes_turns.
ObjectPresent turns_present(const std::string& scene, const std::vector<ObjectId>& ids, std::uint8_t flags = 0) {
  ObjectPresent p = present_in(scene, ids);
  for (auto& e : p.objects) e.flags = static_cast<std::uint8_t>(flags | object_presence::takes_turns);
  return p;
}

// Players 1 and 2 both on a build that takes turns.
struct TurnHarness : OwnerHarness {
  explicit TurnHarness(SessionConfig config = turn_config()) : OwnerHarness(std::move(config)) {
    receive(1, turns_present("Field", {placed(7)}), kChannelOwnership);
    receive(2, turns_present("Field", {placed(7)}), kChannelOwnership);
  }
};

// boss-turns-0119: a sample of the owner's boss with its attack as the hook reads it (attack_read, attacking).
ObjectState attack_state(std::int32_t life, bool attacking, const char* animation = nullptr) {
  ObjectState s = state_at(0, life);
  s.state = static_cast<std::uint8_t>(object_state::attack_read | (attacking ? object_state::attacking : 0));
  if (animation != nullptr) {
    Animation a;
    a.name = animation;
    s.animation = a;
  }
  return s;
}

// The owner's boss attacks and its attack ends (the edge a turn waits for), 250 ms long.
void attack_ends(OwnerHarness& h, ConnectionId owner, std::uint16_t epoch, std::int32_t life) {
  h.receive(owner, ObjectSample{0, placed(7), epoch, attack_state(life, true)}, kChannelObjectSamples);
  h.run(250'000);
  h.receive(owner, ObjectSample{0, placed(7), epoch, attack_state(life, false)}, kChannelObjectSamples);
}

TEST_CASE("boss turns: in a fight the boss goes to the next player every 20 s, round") {
  TurnHarness h;
  h.join(3, "Saria");
  h.receive(3, turns_present("Field", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 6);
  h.stand(2, 10);
  h.stand(3, 3);  // nearest, but the turn goes by player number
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // the fight begins
  h.clear();
  h.run(19 * kSecond + 500'000);
  CHECK(h.asks() == 0);
  h.run(kSecond);
  CHECK(h.asks() == 0);  // 20 s, but no attack of his has ended yet (boss-turns-0119)
  attack_ends(h, 1, 0, 11);
  h.run(250'000);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(h.session.stats().boss_turns == 1);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 11)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  // Player 2's turn: 20 s from the change, then player 3's.
  h.receive(2, ObjectSample{0, placed(7), 1, state_at(0, 10)}, kChannelObjectSamples);
  h.clear();
  h.run(18 * kSecond);
  attack_ends(h, 2, 1, 10);  // an attack's end before its 20 s: no turn
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  h.run(2'500'000);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());  // nor that edge at 20 s (older than boss_turn_edge_us)
  attack_ends(h, 2, 1, 10);
  h.run(250'000);
  REQUIRE(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(7), 1, 3}});
  h.receive(2, HandoverState{0, placed(7), 1, state_at(0, 10)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(3, 2));
  // Player 3's turn, then round to player 1.
  h.receive(3, ObjectSample{0, placed(7), 2, state_at(0, 9)}, kChannelObjectSamples);
  h.clear();
  h.run(20 * kSecond + 500'000);
  attack_ends(h, 3, 2, 9);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 3) == std::vector<HandoverAsk>{{placed(7), 2, 1}});
  CHECK(h.session.stats().boss_turns == 3);
}

TEST_CASE("boss turns: only at a calm moment, to a player near it and up") {
  auto fight = [](OwnerHarness& h) {
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
    h.clear();
  };
  {  // a hit passed on lately waits 3 s past it
    TurnHarness h;
    h.stand(1, 4);
    h.stand(2, 6);
    fight(h);
    h.run(19 * kSecond);
    h.receive(2, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);
    h.run(2 * kSecond);
    attack_ends(h, 1, 0, 11);
    h.run(250'000);
    CHECK(h.asks() == 0);  // its attack ended 2.5 s after the hit
    h.run(kSecond);
    attack_ends(h, 1, 0, 11);
    h.run(250'000);
    CHECK(h.asks() == 1);
  }
  {  // the owner hitting it keeps it
    TurnHarness h;
    h.stand(1, 4);
    h.stand(2, 6);
    fight(h);
    std::int32_t life = 11;
    for (int i = 0; i < 10; ++i) {  // a hit of its own every 4 s, 40 s long
      h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, --life)}, kChannelObjectSamples);
      attack_ends(h, 1, 0, life);
      h.run(4 * kSecond);
    }
    CHECK(h.asks() == 0);
  }
  {  // the other player is 60 m away: no turn
    TurnHarness h;
    h.stand(1, 4);
    h.stand(2, 60);
    fight(h);
    h.run(40 * kSecond);
    attack_ends(h, 1, 0, 11);
    h.run(250'000);
    CHECK(h.asks() == 0);
  }
  {  // the other player's game has not played the intro (unready): no turn
    TurnHarness h;
    h.stand(1, 4);
    h.stand(2, 6);
    h.receive(2, turns_present("Field", {placed(7)}, object_presence::unready), kChannelOwnership);
    fight(h);
    h.run(40 * kSecond);
    attack_ends(h, 1, 0, 11);
    h.run(250'000);
    CHECK(h.asks() == 0);
  }
  {  // a shot of the owner's game in the air (its bolt, just thrown): the turn still passes at the attack's end
    TurnHarness h;
    h.stand(1, 4);
    h.stand(2, 6);
    fight(h);
    h.run(19 * kSecond);
    const ObjectId ball{ObjectKind::made, 1, 40};
    h.receive(1, ObjectSpawn{0, ball, "DungeonBossPhantomGanon_Bullet_LightBall", object_spawn::projectile,
                             state_at(2, 1)},
              kChannelOwnership);
    h.run(kSecond);
    attack_ends(h, 1, 0, 11);
    h.run(250'000);
    CHECK(h.asks() == 1);
  }
  {  // the boss is dying (life 0): no turn
    TurnHarness h;
    h.stand(1, 4);
    h.stand(2, 6);
    fight(h);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 0)}, kChannelObjectSamples);
    h.run(40 * kSecond);
    attack_ends(h, 1, 0, 0);
    h.run(250'000);
    CHECK(h.asks() == 0);
  }
  {  // out of a fight: the plain rules, no turns
    TurnHarness h;
    h.stand(1, 4);
    h.stand(2, 6);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.run(40 * kSecond);
    CHECK(h.session.stats().boss_turns == 0);
  }
}

TEST_CASE("boss-turns-0119: a turn passes only right where the boss's own attack ended in its owner's game") {
  auto fight = [](OwnerHarness& h) {
    h.stand(1, 4);
    h.stand(2, 6);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);
    h.clear();
  };
  {  // a phase with no attack (Phantom Ganon in his paintings, Gohma on the ceiling): never handed over there
    TurnHarness h;
    fight(h);
    for (int i = 0; i < 60; ++i) {
      h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);
      h.run(kSecond);
    }
    CHECK(h.asks() == 0);
  }
  {  // in an attack (or a reaction's tail, which the hook sends as attacking): it waits for that attack's end
    TurnHarness h;
    fight(h);
    for (int i = 0; i < 30; ++i) {
      h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, true)}, kChannelObjectSamples);
      h.run(kSecond);
    }
    CHECK(h.asks() == 0);
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);
    h.run(250'000);
    CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
  {  // an edge that came while the moment was not calm is not kept: the next attack's end
    TurnHarness h;
    fight(h);
    h.run(20 * kSecond);
    h.receive(2, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);
    attack_ends(h, 1, 0, 11);
    h.run(5 * kSecond);  // quiet again after 3 s, but its edge is 5 s old
    CHECK(h.asks() == 0);
    attack_ends(h, 1, 0, 11);
    h.run(250'000);
    CHECK(h.asks() == 1);
  }
  {  // an owner whose samples read no attacks (an older build): its boss keeps its one owner
    TurnHarness h;
    h.stand(1, 4);
    h.stand(2, 6);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
    h.clear();
    h.run(20 * kSecond);
    for (int i = 0; i < 10; ++i) {
      ObjectState on = state_at(0, 11);
      on.state = object_state::attacking;  // (without attack_read the bit means nothing)
      h.receive(1, ObjectSample{0, placed(7), 0, on}, kChannelObjectSamples);
      h.run(250'000);
      h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
      h.run(kSecond);
    }
    CHECK(h.asks() == 0);
  }
  {  // its attack ends into its stun (its own chance time): no turn there
    TurnHarness h;
    fight(h);
    h.run(20 * kSecond);
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, true)}, kChannelObjectSamples);
    h.run(250'000);
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false, "Down_Start")}, kChannelObjectSamples);
    h.run(250'000);
    CHECK(h.asks() == 0);
  }
}

TEST_CASE("boss turns: by default the boss changes player at every attack's end, 4 s at least") {
  SessionConfig config = quiet_config();
  config.boss_turn_us = SessionConfig{}.boss_turn_us;
  REQUIRE(config.boss_turn_us == 4 * kSecond);
  TurnHarness h(config);
  h.stand(1, 4);
  h.stand(2, 6);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);
  h.clear();
  h.run(2 * kSecond);
  attack_ends(h, 1, 0, 11);  // a quick first attack (and the owner's own hit of 12 -> 11 just now): it stays
  h.run(250'000);
  CHECK(h.asks() == 0);
  h.run(5 * kSecond);
  attack_ends(h, 1, 0, 11);  // the next attack's end: player 2's turn
  h.run(250'000);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  h.receive(1, HandoverState{0, placed(7), 0, attack_state(11, false)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.clear();
  h.run(4 * kSecond);
  attack_ends(h, 2, 1, 11);  // player 2's attack ends: back to player 1
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(7), 1, 1}});
}

TEST_CASE("boss turns: a downed player is skipped and gets the boss again once up") {
  TurnHarness h;
  h.join(3, "Saria");
  h.receive(3, turns_present("Field", {placed(7)}), kChannelOwnership);
  h.stand(1, 4);
  h.stand(2, 6);
  h.stand(3, 8);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);
  h.receive(2, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);  // player 2 is down
  h.clear();
  h.run(20 * kSecond);
  attack_ends(h, 1, 0, 11);
  h.run(250'000);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 3}});  // 2 skipped
  h.receive(1, HandoverState{0, placed(7), 0, attack_state(11, false)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(3, 1));
  h.receive(2, DbnoStatus{0, DbnoState::up, 0, 0, 0}, kChannelSession);  // player 2 is back up
  h.clear();
  h.run(20 * kSecond);
  attack_ends(h, 3, 1, 11);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 3) == std::vector<HandoverAsk>{{placed(7), 1, 1}});  // round: 3 -> 1
  h.receive(3, HandoverState{0, placed(7), 1, attack_state(11, false)}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 2, attack_state(10, false)}, kChannelObjectSamples);  // a hit: still a fight
  h.clear();
  h.run(20 * kSecond);
  attack_ends(h, 1, 2, 10);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 2, 2}});  // 2 is in again
}

TEST_CASE("boss turns: a boss leaves an owner who died at once, a paused one after 2 s, never to the down") {
  {  // the owner dies: the boss goes to player 2 at once (a plain enemy waits 10 s)
    OwnerHarness h(turn_config());
    h.stand(1, 4);
    h.stand(2, 6);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
    h.clear();
    h.receive(1, PlayerStatus{0, status::dead}, kChannelSession);
    h.run(500'000);
    CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
  {  // paused: 2 s
    OwnerHarness h(turn_config());
    h.stand(1, 4);
    h.stand(2, 6);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
    h.clear();
    h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
    h.run(1'500'000);
    CHECK(h.asks() == 0);
    h.run(kSecond);
    CHECK(h.asks() == 1);
  }
  {  // the owner dies, the only other player is down: it stays (nobody to fight it)
    OwnerHarness h(turn_config());
    h.stand(1, 4);
    h.stand(2, 6);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
    h.receive(2, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
    h.clear();
    h.receive(1, PlayerStatus{0, status::dead}, kChannelSession);
    h.run(5 * kSecond);
    CHECK(h.asks() == 0);
  }
  {  // a plain enemy still waits the 10 s
    OwnerHarness h(turn_config());
    h.stand(1, 4);
    h.stand(2, 6);
    h.clear();
    h.receive(1, PlayerStatus{0, status::dead}, kChannelSession);
    h.run(5 * kSecond);
    CHECK(h.asks() == 0);
  }
}

TEST_CASE("review-geno-0119-3: a stun right after a boss turn still hands the boss to the stunner") {
  // A turn passes at every attack's end now (#308), and boss_hitter_cooldown_us (8 s) counted from any change of
  // owner refused nearly every stun from another player (Gohma's eye, a ball sent back into a copy Phantom Ganon).
  // A turn starts no hitter cooldown; a hand-over to a stunner still does.
  TurnHarness h(stun_handover(turn_config()));
  h.stand(1, 4);
  h.stand(2, 6);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);
  h.clear();
  h.run(20 * kSecond);
  attack_ends(h, 1, 0, 11);
  h.run(250'000);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});  // the turn
  h.receive(1, HandoverState{0, placed(7), 0, attack_state(11, false)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.clear();
  h.run(kSecond);
  h.receive(1, Damage{0, placed(7), 1, 0, 0, {}, {}}, kChannelOwnership);  // player 1 stuns its copy 1 s later
  REQUIRE(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(7), 1, 1}});
  CHECK(h.session.stats().boss_to_hitter == 1);
  h.receive(2, HandoverState{0, placed(7), 1, attack_state(11, false)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(1, 2));
  h.clear();
  h.run(kSecond);
  h.receive(2, Damage{0, placed(7), 2, 0, 0, {}, {}}, kChannelOwnership);  // a stun back 1 s after a stunner's
  h.run(250'000);
  // fix-528 phase 2: a stun is held only stun_handover_cooldown_us (1 s) after a change of owner now (the 8 s hitter
  // cooldown is for life hits); the client side keeps it from bouncing (no own stun while the owner's boss is in one).
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 2, 2}});
  CHECK(h.session.stats().boss_to_hitter == 2);
}

// fix-528 phase 2 (G1, design-fix-528): a stun by the player who does not own the boss is not held by the life-hit
// holds (boss_hitter_cooldown_us 8 s, boss_owner_hit_hold_us 6 s): only by stun_handover_cooldown_us (1 s) since
// her last change of owner. A life hit keeps both holds. A turn's ask still pending is re-aimed at the stunner.
TEST_CASE("fix-528: a boss stun 3 s after a stun hand-over hands her to the stunner, 0.5 s after: not yet") {
  OwnerHarness h(stun_handover(quiet_config()));
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 4);
  h.stand(2, 6);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.clear();
  h.run(500'000);
  h.receive(1, Damage{0, placed(7), 1, 0, 0, {}, {}}, kChannelOwnership);  // 0.5 s after the change
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  h.run(2'500'000);
  h.receive(1, Damage{0, placed(7), 1, 0, 0, {}, {}}, kChannelOwnership);  // 3 s after
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(7), 1, 1}});
  CHECK(h.session.stats().boss_to_hitter == 2);
}

// fix-boss-sync-0144 (issues 150, 437): a boss stun refused by a term that passes (the 1 s cooldown after a change,
// another ask pending) was dropped: the stunner's boss lay stunned (Gohma's eye open, King Dodongo
// 'Down' after a bomb he ate there) while the owner's moved on, and only the owner could hurt it. It is asked again
// once the term ends, within boss_stun_retry_us.
TEST_CASE("fix-boss-sync-0144: a boss stun refused by the cooldown is asked again once the cooldown ends") {
  OwnerHarness h(stun_handover(quiet_config()));
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 4);
  h.stand(2, 6);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.receive(2, ObjectSample{0, placed(7), 1, state_at(0, 12)}, kChannelObjectSamples);  // 2's stun is over
  h.clear();
  h.run(500'000);
  h.receive(1, Damage{0, placed(7), 1, 0, 0, {}, {}}, kChannelOwnership);  // 0.5 s after the change: refused now
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  h.run(kSecond);  // the cooldown has ended: asked again, no new stun needed
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(7), 1, 1}});
  CHECK(h.session.stats().boss_to_hitter == 2);
  h.receive(2, HandoverState{0, placed(7), 1, state_at(0, 12)}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 2));
  h.clear();
  h.run(3 * kSecond);
  CHECK(h.asks() == 0);  // asked once
}

TEST_CASE("fix-boss-sync-0144: a refused boss stun is not asked again when the owner's boss is stunned too, or late") {
  {
    OwnerHarness h(stun_handover(quiet_config()));
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.stand(1, 4);
    h.stand(2, 6);
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
    h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
    REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
    h.clear();
    h.run(500'000);
    h.receive(1, Damage{0, placed(7), 1, 0, 0, {}, {}}, kChannelOwnership);  // refused: the cooldown
    h.receive(2, ObjectSample{0, placed(7), 1, attack_state(12, false, "Down")}, kChannelObjectSamples);
    h.run(2 * kSecond);
    CHECK(messages_to<HandoverAsk>(h, 2).empty());  // both games show her stun: no change of owner cuts it
    CHECK(h.session.stats().boss_to_hitter == 1);
  }
  {
    std::vector<std::string> lines;
    SessionConfig config = quiet_config();
    config.log = [&lines](const std::string& line) { lines.push_back(line); };
    config.stun_handover_cooldown_us = 3'000'000;  // a hold longer than boss_stun_retry_us (1.5 s)
    OwnerHarness h(stun_handover(config));
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.stand(1, 4);
    h.stand(2, 6);
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
    h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
    h.receive(2, ObjectSample{0, placed(7), 1, state_at(0, 12)}, kChannelObjectSamples);
    h.clear();
    h.run(500'000);
    h.receive(1, Damage{0, placed(7), 1, 0, 0, {}, {}}, kChannelOwnership);
    h.run(4 * kSecond);
    CHECK(messages_to<HandoverAsk>(h, 2).empty());
    CHECK(std::any_of(lines.begin(), lines.end(), [](const std::string& l) {
      return l.find("boss stun: ") == 0 && l.find("was not handed over within 1500 ms (its owner had just changed)") !=
                                               std::string::npos;
    }));
  }
  {
    SessionConfig off = quiet_config();  // the switch: as before
    off.boss_stun_retry_us = 0;
    OwnerHarness h(stun_handover(off));
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.stand(1, 4);
    h.stand(2, 6);
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
    h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
    h.receive(2, ObjectSample{0, placed(7), 1, state_at(0, 12)}, kChannelObjectSamples);
    h.clear();
    h.run(500'000);
    h.receive(1, Damage{0, placed(7), 1, 0, 0, {}, {}}, kChannelOwnership);
    h.run(2 * kSecond);
    CHECK(messages_to<HandoverAsk>(h, 2).empty());
  }
}

TEST_CASE("fix-528: a boss stun 2 s after the owner's own hit hands her over, a life hit does not") {
  {
    OwnerHarness h(stun_handover(quiet_config()));  // the defaults: a life hit never hands a boss over
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 12)}, kChannelObjectSamples);
    h.stand(1, 4);
    h.stand(2, 6);
    h.run(2 * kSecond);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // the owner's own hit
    h.clear();
    h.run(2 * kSecond);
    h.receive(2, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);  // a life hit: stays
    CHECK(h.asks() == 0);
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);  // the eye stun
    CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
  {
    OwnerHarness h(stun_handover(hit_handover_config()));  // a build that hands a boss over on a life hit: both holds as before
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 12)}, kChannelObjectSamples);
    h.stand(1, 4);
    h.stand(2, 6);
    h.run(2 * kSecond);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
    h.clear();
    h.run(2 * kSecond);
    h.receive(2, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);
    CHECK(h.asks() == 0);  // the owner hit it 2 s ago (boss_owner_hit_hold_us)
  }
}

TEST_CASE("fix-528: a stun while a boss turn is asked: the answer hands her to the stunner, one change") {
  TurnHarness h(stun_handover(turn_config()));
  h.join(3, "Saria");
  h.receive(3, turns_present("Field", {placed(7)}), kChannelOwnership);
  h.stand(1, 4);
  h.stand(2, 6);
  h.stand(3, 8);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);
  h.clear();
  h.run(20 * kSecond);
  attack_ends(h, 1, 0, 11);
  h.run(250'000);
  const auto turn = messages_to<HandoverAsk>(h, 1);
  REQUIRE(turn.size() == 1);  // the turn, to the next player
  const std::uint8_t stunner = turn[0].to_player == 2 ? 3 : 2;
  h.receive(stunner, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 1).size() == 1);  // no second ask: the pending one is re-aimed
  h.receive(1, HandoverState{0, placed(7), 0, attack_state(11, false)}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(stunner, 1));
  CHECK(h.session.stats().boss_to_hitter == 1);
}

TEST_CASE("fix-528: a stun while another stun's ask is pending, or in her finish, changes nothing, and the fight line") {
  std::vector<std::string> lines;
  SessionConfig config;
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  OwnerHarness h(stun_handover(config));
  h.join(3, "Saria");
  h.receive(3, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 12)}, kChannelObjectSamples);
  h.stand(1, 4);
  h.stand(2, 6);
  h.stand(3, 8);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  h.receive(3, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);  // a non-turn ask pending: kept
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  // fix-boss-sync-0144: the new owner's boss is in the stun player 3 made too: 3's kept stun is not asked again.
  h.receive(2, ObjectSample{0, placed(7), 1, attack_state(12, false, "Down")}, kChannelObjectSamples);
  h.clear();
  h.run(2 * kSecond);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  h.receive(2, ObjectSample{0, placed(7), 1, state_at(0, 0)}, kChannelObjectSamples);  // her finish
  h.receive(3, Damage{0, placed(7), 1, 0, 0, {}, {}}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  h.run(kSecond);
  const auto fight = std::find_if(lines.begin(), lines.end(),
                                  [](const std::string& l) { return l.rfind("boss fight: ", 0) == 0; });
  REQUIRE(fight != lines.end());
  CHECK(fight->find("owner changes 1 (turn 0, stun 1, finder 0, unready 0, other 0)") != std::string::npos);
  CHECK(fight->find("stuns asked 3 given 1, refused: cooldown 0, owner hit 0, ask pending 1, stunner unfit 0, "
                    "finish 1; refused stuns asked again: given 0, owner stunned too 1, lapsed 0; kept with the owner 0 (its end)") !=
        std::string::npos);
}

// ai-turns: a plain enemy takes turns only of a kind its owner's game lists (object_presence::takes_turns), at most
// once per 15 s. Its fight lasts 12 s after a hit, so the cases hit it at 0 s and at 10 s (the turn is due at 16 s).
void enemy_fight(OwnerHarness& h, std::int32_t life_after) {
  h.receive(1, ObjectSample{0, placed(7), 0, attack_state(life_after + 1, false)}, kChannelObjectSamples);  // a hit
  h.clear();
  h.run(10 * kSecond);
  h.receive(1, ObjectSample{0, placed(7), 0, attack_state(life_after, false)}, kChannelObjectSamples);  // a hit again
}

SessionConfig enemy_turn_config() {
  SessionConfig config = turn_config();
  config.boss_turn_us = SessionConfig{}.boss_turn_us;  // 4 s
  return config;
}

TEST_CASE("ai-turns: a plain enemy in a fight takes a turn among the players near it, not before 15 s") {
  const SessionConfig config = enemy_turn_config();
  REQUIRE(config.enemy_turns);  // on by default: the kinds are the hook's list (takes_turns)
  {  // both players at it: player 2's turn at its attack's end after 15 s
    TurnHarness h(config);
    h.stand(1, 3);
    h.stand(2, 5);
    enemy_fight(h, 10);
    h.run(6 * kSecond);
    attack_ends(h, 1, 0, 10);
    h.run(250'000);
    CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    CHECK(h.session.stats().enemy_turns == 1);
    CHECK(h.session.stats().boss_turns == 0);
  }
  {  // an attack's end at 7 s (the report 138 shuttle): one move per 15 s, so none
    TurnHarness h(config);
    h.stand(1, 3);
    h.stand(2, 5);
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);
    h.clear();
    h.run(7 * kSecond);
    attack_ends(h, 1, 0, 11);
    h.run(250'000);
    CHECK(h.asks() == 0);
    CHECK(h.session.stats().enemy_turns == 0);
  }
  {  // player 2 is 20 m off: not fighting it, no turn (a boss would take 40 m)
    TurnHarness h(config);
    h.stand(1, 3);
    h.stand(2, 20);
    enemy_fight(h, 10);
    h.run(6 * kSecond);
    attack_ends(h, 1, 0, 10);
    h.run(250'000);
    CHECK(h.session.stats().enemy_turns == 0);
  }
  {  // its owner is 20 m off (not one of two near): no turn
    TurnHarness h(config);
    h.stand(1, 20);
    h.stand(2, 5);
    enemy_fight(h, 10);
    h.run(6 * kSecond);
    attack_ends(h, 1, 0, 10);
    h.run(250'000);
    CHECK(h.session.stats().enemy_turns == 0);
  }
  {  // player 2 is dead: no turn (one fit player near)
    TurnHarness h(config);
    h.stand(1, 3);
    h.stand(2, 5);
    h.receive(2, PlayerStatus{0, status::dead}, kChannelSession);
    enemy_fight(h, 10);
    h.run(6 * kSecond);
    attack_ends(h, 1, 0, 10);
    h.run(250'000);
    CHECK(h.session.stats().enemy_turns == 0);
  }
  {  // a kind its owner's game does not list (no takes_turns): it keeps the player it fights
    TurnHarness h(config);
    h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
    h.stand(1, 3);
    h.stand(2, 5);
    enemy_fight(h, 10);
    h.run(6 * kSecond);
    attack_ends(h, 1, 0, 10);
    h.run(250'000);
    CHECK(h.asks() == 0);
    CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  }
  {  // the switch
    SessionConfig off = config;
    off.enemy_turns = false;
    TurnHarness h(off);
    h.stand(1, 3);
    h.stand(2, 5);
    enemy_fight(h, 10);
    h.run(6 * kSecond);
    attack_ends(h, 1, 0, 10);
    h.run(250'000);
    CHECK(h.asks() == 0);
  }
}

TEST_CASE("ai-turns: a turn goes to the near player with fewer fighting enemies, never to an equal one") {
  const SessionConfig config = enemy_turn_config();
  {  // player 1 owns two fighting enemies, player 2 none: the turn of the first goes to player 2
    TurnHarness h(config);
    h.receive(1, turns_present("Field", {placed(7), placed(8)}), kChannelOwnership);
    h.receive(2, turns_present("Field", {placed(7), placed(8)}), kChannelOwnership);
    h.stand(1, 3);
    h.stand(2, 5);
    h.receive(1, ObjectSample{0, placed(8), 0, attack_state(11, false)}, kChannelObjectSamples);
    enemy_fight(h, 10);
    h.receive(1, ObjectSample{0, placed(8), 0, attack_state(10, false)}, kChannelObjectSamples);
    h.run(6 * kSecond);
    attack_ends(h, 1, 0, 10);
    h.run(250'000);
    CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
  {  // one fighting enemy each: nobody has fewer, so no turn (a spread pack stays spread)
    TurnHarness h(config);
    h.receive(2, turns_present("Field", {placed(8)}), kChannelOwnership);  // player 2 reports it first: its owner
    h.receive(1, turns_present("Field", {placed(7), placed(8)}), kChannelOwnership);
    h.stand(1, 3);
    h.stand(2, 5);
    h.receive(2, ObjectSample{0, placed(8), 0, attack_state(11, false)}, kChannelObjectSamples);
    enemy_fight(h, 10);
    h.receive(2, ObjectSample{0, placed(8), 0, attack_state(10, false)}, kChannelObjectSamples);
    h.run(6 * kSecond);
    REQUIRE(h.session.object_owner(placed(8)) == owned(2, 0));
    attack_ends(h, 1, 0, 10);
    h.run(250'000);
    CHECK(h.session.stats().enemy_turns == 0);
  }
}

TEST_CASE("ai-turns: three players near one enemy: one move per 15 s at most, round, never back and forth") {
  TurnHarness h(enemy_turn_config());
  h.join(3, "Saria");
  h.receive(3, turns_present("Field", {placed(7)}), kChannelOwnership);
  h.stand(1, 3);
  h.stand(2, 5);
  h.stand(3, 7);
  h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);
  h.clear();
  ConnectionId owner = 1;
  std::uint16_t epoch = 0;
  std::int32_t life = 11;
  std::vector<ConnectionId> owners{1};
  // 90 s of a fight: a hit every 10 s, an attack's end every 5 s, a move answered at once.
  for (int step = 1; step <= 18; ++step) {
    h.run(5 * kSecond);
    if (step % 2 == 0) {
      h.receive(owner, ObjectSample{0, placed(7), epoch, attack_state(--life, false)}, kChannelObjectSamples);
    }
    attack_ends(h, owner, epoch, life);
    h.run(250'000);
    const auto asks = messages_to<HandoverAsk>(h, owner);
    if (!asks.empty()) {
      h.receive(owner, HandoverState{0, placed(7), epoch, attack_state(life, false)}, kChannelOwnership);
      owner = asks.front().to_player;
      ++epoch;
      owners.push_back(owner);
      h.receive(owner, ObjectSample{0, placed(7), epoch, attack_state(life, false)}, kChannelObjectSamples);
    }
    h.clear();
  }
  CHECK(h.session.stats().enemy_turns == owners.size() - 1);
  CHECK(h.session.stats().enemy_turns <= 6);  // 90 s / 15 s
  CHECK(h.session.stats().enemy_turns >= 3);  // and it does turn
  for (std::size_t i = 2; i < owners.size(); ++i) CHECK(owners[i] != owners[i - 2]);  // 1 2 3 1 ..., no A-B-A
}

TEST_CASE("review-geno-0119-4: a boss takes a turn after 4 s, a plain enemy needs 15 s") {
  // A plain enemy's AI chases only its owner's Link: a turn at each attack's end walked it to the other player and
  // back (report 138's shuttle). A boss passes the turn after boss_turn_us.
  TurnHarness h(enemy_turn_config());
  h.stand(1, 3);
  h.stand(2, 5);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);
  h.clear();
  h.run(7 * kSecond);
  attack_ends(h, 1, 0, 11);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(h.session.stats().boss_turns == 1);
}

TEST_CASE("every enemy in a fight leaves an owner who died at once, out of a fight after 10 s") {
  OwnerHarness h(turn_config());
  h.stand(1, 3);
  h.stand(2, 30);  // far: no near or chase rule
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // its fight
  REQUIRE(h.session.object_in_fight(placed(7), h.now));
  h.clear();
  h.receive(1, PlayerStatus{0, status::dead}, kChannelSession);
  h.run(500'000);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
}

TEST_CASE("boss-turns-0119: the old owner's attack is never read as the new owner's attack end") {
  std::vector<std::string> lines;
  SessionConfig config = turn_config();
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  TurnHarness h(config);
  h.stand(1, 4);
  h.stand(2, 6);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);
  h.clear();
  h.run(20 * kSecond);
  attack_ends(h, 1, 0, 11);
  h.run(250'000);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  h.receive(1, HandoverState{0, placed(7), 0, attack_state(11, true)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.clear();
  // Player 2's first sample says between moves: no edge of player 2's (player 1's "attacking" was its own).
  h.run(21 * kSecond);
  h.receive(2, ObjectSample{0, placed(7), 1, attack_state(11, false)}, kChannelObjectSamples);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  attack_ends(h, 2, 1, 11);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(7), 1, 1}});
  // One log line per turn, naming why (the proof runs read it).
  std::size_t said = 0;
  for (const std::string& line : lines) {
    if (line.starts_with("boss turns: ") && line.find(": its attack ended: to player ") != std::string::npos) ++said;
  }
  CHECK(said == 2);
}

TEST_CASE("boss-turns-older-0119: a game of an older build (no takes_turns) is never given a turn, the next one is") {
  OwnerHarness h(turn_config());
  h.join(3, "Saria");
  h.receive(1, turns_present("Field", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);  // an older build: no takes_turns
  h.receive(3, turns_present("Field", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 4);
  h.stand(2, 5);
  h.stand(3, 6);
  h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);
  h.clear();
  h.run(20 * kSecond);
  attack_ends(h, 1, 0, 11);
  h.run(250'000);
  // Player 2 is next by number but would keep it for good (it sends no attack end): player 3 gets the turn.
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 3}});
  // With only the older game near, no turn at all: the boss keeps its owner, as before boss turns.
  OwnerHarness two(turn_config());
  two.receive(1, turns_present("Field", {placed(7)}), kChannelOwnership);
  two.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  two.stand(1, 4);
  two.stand(2, 5);
  two.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);
  two.clear();
  for (int i = 0; i < 5; ++i) {
    two.run(10 * kSecond);
    attack_ends(two, 1, 0, 11);
    two.run(250'000);
  }
  CHECK(two.asks() == 0);
  CHECK(two.session.stats().boss_turns == 0);
  // Its presence says takes_turns later (a rejoin on a new build): its next presence counts.
  two.receive(2, turns_present("Field", {placed(7)}), kChannelOwnership);
  attack_ends(two, 1, 0, 11);
  two.run(250'000);
  CHECK(two.asks() == 1);
}

// Row 215 (owner's playtest, 0.11.8): Ganon at life 0 went from game to game in his finish (each copy's hit asked
// him over to its hitter) and nobody could stab him. No rule hands a boss over in its finish (life 0 or its death).
ObjectState dying_state(std::int32_t life, const char* animation) {
  ObjectState s = state_at(0, life);
  Animation a;
  a.name = animation;
  s.animation = a;
  return s;
}

TEST_CASE("row 215: a boss at life 0 stays with its owner's game: hits, the near rule, a paused owner") {
  std::vector<std::string> lines;
  SessionConfig config = hit_handover_config();  // the hitter rule for every hit, and the near rule on
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  OwnerHarness h(stun_handover(config));
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 0)}, kChannelObjectSamples);  // his finish
  h.stand(1, 12);  // the owner by the wall, player 2 at the boss
  h.stand(2, 3);
  h.run(7 * kSecond);  // past the owner's own blow (boss_owner_hit_hold_us); the near rule's hold meanwhile
  CHECK(h.asks() == 0);
  h.clear();
  const auto kept = h.session.stats().boss_finish_kept;
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);  // the stab in a copy
  h.receive(2, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);
  CHECK(messages_to<Damage>(h, 1).size() == 2);  // the hits still go to the owner
  CHECK(h.asks() == 0);
  CHECK(h.session.stats().boss_to_hitter == 0);
  CHECK(h.session.stats().boss_finish_kept == kept + 2);  // both asked by the hitter rule, neither made
  h.run(70 * kSecond);  // the near rule in the fight, then the out-of-fight rules after its lock
  CHECK(h.asks() == 0);
  h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);  // an owner that stands still
  h.run(10 * kSecond);
  CHECK(h.asks() == 0);
  CHECK(h.session.stats().boss_to_near == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  // One line for the finish, however many asks it kept from being made (proof runs read it).
  const auto said = std::count_if(lines.begin(), lines.end(), [](const std::string& line) {
    return line.starts_with("boss finish: ") && line.find("at life 0 stays with player 1 (not to player 2)") !=
                                                    std::string::npos;
  });
  CHECK(said == 1);
  // Its next phase refills its life (Ganondorf's, Twinrova's): the rules work as before.
  h.receive(1, PlayerStatus{0, 0}, kChannelSession);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(h.session.stats().boss_to_hitter == 1);
}

TEST_CASE("row 215: a boss in its death animation stays, as does one whose answer comes at life 0") {
  SUBCASE("its death animation, life not yet 0") {
    OwnerHarness h(stun_handover(quiet_config()));
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, dying_state(2, "Dead_Fall")}, kChannelObjectSamples);
    h.stand(1, 4);
    h.stand(2, 6);
    h.run(7 * kSecond);  // past the owner's own blow (12 -> 2 reads as one: boss_owner_hit_hold_us)
    h.clear();
    const auto kept = h.session.stats().boss_finish_kept;
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
    CHECK(h.asks() == 0);
    CHECK(h.session.stats().boss_finish_kept == kept + 1);  // this guard refused it, not the hold
    CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  }
  SUBCASE("asked while it lived, answered in its finish") {
    OwnerHarness h(stun_handover(quiet_config()));
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 5)}, kChannelObjectSamples);
    h.stand(1, 4);
    h.stand(2, 6);
    h.run(7 * kSecond);  // past the owner's own blow (12 -> 5 reads as one: boss_owner_hit_hold_us)
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);  // a stun: the ask
    REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    h.clear();
    h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 0)}, kChannelOwnership);  // the last hit landed meanwhile
    CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
    CHECK(messages_to<HandoverState>(h, 2).empty());  // the new owner's state never sent
    CHECK(messages_to<ObjectOwner>(h, 2).empty());
    CHECK(h.session.stats().boss_finish_kept == 1);
  }
}

TEST_CASE("row 215: boss turns never pass a boss on at life 0, even at its attack's end") {
  OwnerHarness h(turn_config());
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 6);
  h.stand(2, 10);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // the fight begins
  h.run(21 * kSecond);
  h.clear();
  attack_ends(h, 1, 0, 0);  // the blow that took the last of its life ends its attack
  h.run(30 * kSecond);
  CHECK(h.asks() == 0);
  CHECK(h.session.stats().boss_turns == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
}

TEST_CASE("gohma-sync: by default a boss hit that takes life stays with the owner, a stun hands it over") {
  OwnerHarness h(stun_handover(quiet_config()));  // the defaults
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // a fight
  h.stand(1, 12);  // the owner by the wall, player 2 at the boss: no near-player move
  h.stand(2, 3);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 2, 1, {}, {}}, kChannelOwnership);
  // The hit goes to the owner, who takes it off its boss; no ask.
  REQUIRE(messages_to<Damage>(h, 1).size() == 1);
  CHECK(messages_to<Damage>(h, 1)[0].amount == 2);
  CHECK(h.asks() == 0);
  h.run(30 * kSecond);  // hits every few seconds, player 2 standing nearer all along
  for (int i = 0; i < 5; ++i) {
    h.receive(2, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);
    h.run(3 * kSecond);
  }
  CHECK(h.asks() == 0);
  CHECK(h.session.stats().boss_to_hitter == 0);
  CHECK(h.session.stats().boss_to_near == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  // Player 2's seed stuns its copy (DAMAGE 0): that one hands the boss over.
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(h.session.stats().boss_to_hitter == 1);
}

TEST_CASE("issue 150: a DAMAGE of 0 (a stun in the hitter's game) asks for the boss, harmless to the owner") {
  OwnerHarness h(stun_handover(quiet_config()));
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 4);
  h.stand(2, 6);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  CHECK(messages_to<HandoverState>(h, 2) ==
        std::vector<HandoverState>{{1, placed(7), 1, state_at(0, 12)}});
}

// ai-stuns: a nut, boomerang or hookshot stun on a plain enemy's copy (a DAMAGE of 0) hands the enemy to the
// stunner, whose game has the stunned enemy; every other game follows the new owner, a third one too.
TEST_CASE("ai-stuns: a stun on a plain enemy's copy hands it to the stunner, and a third game follows") {
  OwnerHarness h;
  h.join(3, "Saria");
  h.receive(3, present_in("Field", {placed(7)}), kChannelOwnership);
  h.stand(1, 4);  // all three near it: a hit with life would not move it
  h.stand(2, 6);
  h.stand(3, 8);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(h.session.stats().stun_to_stunner == 1);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  CHECK(messages_to<ObjectOwner>(h, 3) == std::vector<ObjectOwner>{{placed(7), 2, 1, 0}});
  // The stunner's samples (its stunned enemy) reach the third game.
  h.clear();
  h.receive(2, ObjectSample{0, placed(7), 1, state_at(1, 12)}, kChannelObjectSamples);
  CHECK(messages_to<ObjectSample>(h, 3).size() == 1);
  // Player 3's stun within 1 s of the change waits (stun_handover_cooldown_us).
  h.run(kSecond / 2);
  h.clear();
  h.receive(3, Damage{0, placed(7), 1, 0, 0, {}, {}}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  // After it, player 1's stun takes it back, though player 1 gave it up lately, player 2 stands by it and the 5 s
  // cooldown of the other rules still runs (geno-polish-ai: a stun right after a change was lost).
  h.run(kSecond);
  h.clear();
  h.receive(1, Damage{0, placed(7), 1, 0, 0, {}, {}}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(7), 1, 1}});
  CHECK(h.session.stats().stun_to_stunner == 2);

  OwnerHarness far;  // a stunner over 30 m from it: no move
  far.stand(1, 4);
  far.stand(2, 60);
  far.clear();
  far.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  CHECK(far.asks() == 0);
}

// Hand-over life (fable-g2-bosses, rows 104/118, issue 150): the life the new
// owner gets has every hit in it, none twice.
TEST_CASE("boss hand-over: a hit passed on after the ask is taken off the answer's life (H2)") {
  for (const bool window : {true, false}) {
    CAPTURE(window);
    SessionConfig config = quiet_config();
    if (!window) config.hit_window_us = 1;  // the old cap alone cannot hide it here
    OwnerHarness h(stun_handover(config));
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 20)}, kChannelObjectSamples);
    h.stand(1, 4);
    h.stand(2, 6);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);  // a stun: the ask goes out
    REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    h.receive(2, Damage{0, placed(7), 0, 3, 1, {}, {}}, kChannelOwnership);  // read by 1 after the ask
    h.now += 10;
    h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 20)}, kChannelOwnership);
    REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
    CHECK(messages_to<HandoverState>(h, 2) == std::vector<HandoverState>{{1, placed(7), 1, state_at(0, 17)}});
  }
}

// fix-boss-refill-hits: the owner's boss refilled (its next phase) inside the hit window of the hits that ended the
// phase before. The window's base was the life before the refill, so a hand-over in it capped the new owner's life
// there (0 here: the boss kept by its old owner as if in its finish, and its life read 0): the refill lost.
TEST_CASE("boss hand-over: a refill inside the hit window is not capped back to the life before it") {
  std::vector<std::string> lines;
  SessionConfig config = quiet_config();
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  OwnerHarness h(stun_handover(config));
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 3)}, kChannelObjectSamples);
  h.stand(1, 4);
  h.stand(2, 6);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 3, 1, {}, {}}, kChannelOwnership);  // the phase's last hit, by the guest
  CHECK(messages_to<HandoverAsk>(h, 1).empty());                            // (a life hit stays with its owner)
  h.now += 10;
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 0)}, kChannelObjectSamples);   // taken
  h.now += 10;
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 20)}, kChannelObjectSamples);  // the refill
  CHECK(std::count(lines.begin(), lines.end(), "boss: life raise an object old=0 new=20 by=1") == 1);
  h.receive(2, Damage{0, placed(7), 0, 2, 2, {}, {}}, kChannelOwnership);  // the guest's first hit after it
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);  // a stun: the ask goes out
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  h.now += 10;
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 18)}, kChannelOwnership);  // its hit in
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  CHECK(messages_to<HandoverState>(h, 2) == std::vector<HandoverState>{{1, placed(7), 1, state_at(0, 18)}});

  // An older game answers with the life as read (the hit not in it yet): still taken off, once.
  OwnerHarness old(stun_handover(quiet_config()));
  old.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  old.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 3)}, kChannelObjectSamples);
  old.stand(1, 4);
  old.stand(2, 6);
  old.clear();
  old.receive(2, Damage{0, placed(7), 0, 3, 1, {}, {}}, kChannelOwnership);
  old.now += 10;
  old.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 0)}, kChannelObjectSamples);
  old.now += 10;
  old.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 20)}, kChannelObjectSamples);
  old.receive(2, Damage{0, placed(7), 0, 2, 2, {}, {}}, kChannelOwnership);
  old.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  REQUIRE(messages_to<HandoverAsk>(old, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  old.now += 10;
  old.receive(1, HandoverState{0, placed(7), 0, state_at(0, 20)}, kChannelOwnership);
  REQUIRE(old.session.object_owner(placed(7)) == owned(2, 1));
  CHECK(messages_to<HandoverState>(old, 2) == std::vector<HandoverState>{{1, placed(7), 1, state_at(0, 18)}});
}

// fix-boss-refill-hits: a game that joins after the refill gets the refilled life (the owner's last sample).
TEST_CASE("boss life: a refill reaches every copy at once, and a late joiner gets the refilled life") {
  OwnerHarness h;
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 2)}, kChannelObjectSamples);
  h.clear();
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 20)}, kChannelObjectSamples);  // the refill
  REQUIRE(messages_to<ObjectSample>(h, 2).size() == 1);
  CHECK(messages_to<ObjectSample>(h, 2)[0].state.life == state_at(0, 20).life);
  // A game that joins after it is told its owner, then takes the owner's next sample: the refilled life (no life of
  // the phase before is kept for it anywhere).
  h.join(3, "Saria");
  h.receive(3, present_in("Field", {placed(7)}), kChannelOwnership);
  CHECK(messages_to<ObjectOwner>(h, 3).size() == 1);
  h.clear();
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 20)}, kChannelObjectSamples);
  const auto news = messages_to<ObjectSample>(h, 3);
  REQUIRE(news.size() == 1);
  CHECK(news[0].state.life == state_at(0, 20).life);
}

TEST_CASE("boss hand-over: a hit already in the answer's life is not taken off again") {
  OwnerHarness h(stun_handover(quiet_config()));
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 20)}, kChannelObjectSamples);
  h.stand(1, 4);
  h.stand(2, 6);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 3, 1, {}, {}}, kChannelOwnership);  // before the ask
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);  // the ask
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 17)}, kChannelOwnership);  // its pending hit in
  CHECK(messages_to<HandoverState>(h, 2) == std::vector<HandoverState>{{1, placed(7), 1, state_at(0, 17)}});
  // An older game answers with the life as read: the old cap still takes the hit off, once.
  OwnerHarness old(stun_handover(quiet_config()));
  old.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  old.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 20)}, kChannelObjectSamples);
  old.stand(1, 4);
  old.stand(2, 6);
  old.clear();
  old.receive(2, Damage{0, placed(7), 0, 3, 1, {}, {}}, kChannelOwnership);
  old.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  old.receive(1, HandoverState{0, placed(7), 0, state_at(0, 20)}, kChannelOwnership);
  CHECK(messages_to<HandoverState>(old, 2) == std::vector<HandoverState>{{1, placed(7), 1, state_at(0, 17)}});
}

TEST_CASE("boss hand-over: the new owner's own DAMAGE from before it comes back to it (H4)") {
  OwnerHarness h(stun_handover(quiet_config()));
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 4);
  h.stand(2, 6);
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.clear();
  const Damage crossed{0, placed(7), 0, 2, 1, {}, {}};  // sent by 2 at epoch 0, while its was a copy
  h.receive(2, crossed, kChannelOwnership);
  Damage back = crossed;
  back.player_number = 2;
  CHECK(messages_to<Damage>(h, 2) == std::vector<Damage>{back});
  CHECK(messages_to<Damage>(h, 1).empty());
  CHECK(h.session.stats().damage_returned == 1);
  h.clear();
  const auto dropped = h.session.stats().damage_dropped;
  h.receive(2, Damage{0, placed(7), 1, 2, 1, {}, {}}, kChannelOwnership);  // the current epoch: its own
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);  // a stun: nothing to take off
  CHECK(h.sent.empty());
  CHECK(h.session.stats().damage_returned == 1);
  CHECK(h.session.stats().damage_dropped == dropped + 2);
}

TEST_CASE("DAMAGE in the owner hold waits for the owner (H5)") {
  HoldHarness h;
  h.receive(1, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(1, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);  // kept; 1 is chosen: in its life
  for (int i = 0; i < 16; ++i) {
    h.receive(2, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);  // the 16th is one too many
  }
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);  // nothing to keep
  CHECK(messages_to<Damage>(h, 1).empty());
  CHECK(h.session.stats().damage_held == 16);
  CHECK(h.session.stats().damage_dropped == 2);
  h.tick(2'000'000);
  REQUIRE(h.session.object_owner(placed(7)) == owned(1, 0));
  const auto hits = messages_to<Damage>(h, 1);
  CHECK(hits.size() == 15);
  for (const Damage& d : hits) CHECK(d.player_number == 2);
  CHECK(messages_to<Damage>(h, 2).empty());
}

TEST_CASE("a hit by the player near it, its owner well away, takes it at once, the hit is kept") {
  OwnerHarness h;
  h.stand(1, 50);
  h.stand(2, 2);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 3, 1, {}, {}}, kChannelOwnership);
  const auto to1 = h.to(1);
  REQUIRE(to1.size() == 2);  // the hit first, then the ask
  CHECK(std::get<Damage>(to1[0].message).amount == 3);
  CHECK(std::get<HandoverAsk>(to1[1].message) == HandoverAsk{placed(7), 0, 2});
  CHECK(h.session.object_in_fight(placed(7), h.now));
  // The owner answers before its game took the life off: the new owner
  // still gets 12 - 3.
  h.clear();
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  CHECK(messages_to<HandoverState>(h, 2) ==
        std::vector<HandoverState>{{1, placed(7), 1, state_at(0, 9)}});
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
}

TEST_CASE("an answer that already has the hit in it is not lowered twice") {
  OwnerHarness h;
  h.stand(1, 50);
  h.stand(2, 2);
  h.receive(2, Damage{0, placed(7), 0, 3, 1, {}, {}}, kChannelOwnership);
  h.clear();
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 8)}, kChannelOwnership);
  CHECK(messages_to<HandoverState>(h, 2) ==
        std::vector<HandoverState>{{1, placed(7), 1, state_at(0, 8)}});
}

TEST_CASE("hits by a player in the same fight as the owner do not move the enemy") {
  OwnerHarness h;
  h.stand(1, 3);
  h.stand(2, 2);
  h.clear();
  for (int i = 0; i < 5; ++i) h.receive(2, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);
  CHECK(messages_to<Damage>(h, 1).size() == 5);
  CHECK(h.asks() == 0);
  h.run(11 * kSecond);  // and the fight they started keeps it there
  CHECK(h.asks() == 0);
}

// Issue 101: an enemy chased player 2 from afar in 2's game; its owner's
// enemy (at x = 0) stayed home, so no distance said 2 was near it.
namespace {
ObjectPresent chasing_in(const std::string& scene, std::vector<ObjectId> ids) {
  ObjectPresent p = present_in(scene, std::move(ids));
  for (ObjectPresence& e : p.objects) e.flags = object_presence::awake | object_presence::targeting;
  return p;
}
}  // namespace

TEST_CASE("issue 101: a copy that chases its player gives that player the enemy, wherever it is") {
  OwnerHarness h;
  h.stand(1, 34);
  h.stand(2, 60);  // led its copy far off
  h.run(4 * kSecond);
  CHECK(h.asks() == 0);  // no distance rule can see it
  h.receive(2, chasing_in("Field", {placed(7)}), kChannelOwnership);
  h.run(250'000);
  CHECK(h.asks() == 0);
  h.run(500'000);
  REQUIRE(h.asks() == 1);
  CHECK(messages_to<HandoverAsk>(h, 1)[0] == HandoverAsk{placed(7), 0, 2});
  CHECK(h.session.stats().handover_chased == 1);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));

  // Now the owner, 2 says the same: a fight, it stays. 1's copy chasing 1
  // later does not pull it back while 2's own enemy chases 2.
  h.receive(2, chasing_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(1, chasing_in("Field", {placed(7)}), kChannelOwnership);
  h.clear();
  h.run(10 * kSecond);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
}

TEST_CASE("row 138(8): an area claim by two players stays with the owner, and when it leaves the one still in the area gets it") {
  // Jabu-Jabu's mouth (coop_sensor_claim.h): each game flags him targeting while its own Link is in his area.
  OwnerHarness h;
  h.stand(1, 3);  // the owner, 1, at the mouth
  h.stand(2, 4);  // and 2 at it too: no distance rule moves it
  h.run(4 * kSecond);
  h.receive(1, chasing_in("Field", {placed(7)}), kChannelOwnership);
  const auto claimed = h.now;  // the owner's last claim: its fight lock runs from here
  h.receive(2, chasing_in("Field", {placed(7)}), kChannelOwnership);
  h.run(4 * kSecond);
  CHECK(h.asks() == 0);  // the owner's own claim is a fight: it keeps him
  // 1 leaves the area (present, no claim). 2 gets him once 1's fight lock has run out, not before.
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  h.run(quiet_config().fight_lock_us - (h.now - claimed) - kSecond);
  CHECK(h.asks() == 0);
  h.run(2 * kSecond);
  REQUIRE(messages_to<HandoverAsk>(h, 1).size() == 1);
  CHECK(messages_to<HandoverAsk>(h, 1)[0] == HandoverAsk{placed(7), 0, 2});
}

// fix-owner-bounce-0144 (log keep-ip28-owner-bounce): a Deku Baba both players stand 3 m from. Each game's own
// copy wants to bite its own Link and flags targeting (put-back / brain ask -> ChaseStep) every tick.
namespace {
// Runs the session `span` in 1 s steps; each step the players in `flagging` say targeting, the others plain present.
void claims_for(OwnerHarness& h, std::uint64_t span, const std::vector<std::uint8_t>& flagging,
                const std::vector<std::uint8_t>& plain) {
  for (std::uint64_t done = 0; done < span; done += kSecond) {
    for (const auto p : flagging) h.receive(p, chasing_in("Field", {placed(7)}), kChannelOwnership);
    for (const auto p : plain) h.receive(p, present_in("Field", {placed(7)}), kChannelOwnership);
    h.run(kSecond);
  }
}
}  // namespace

TEST_CASE("fix-owner-bounce-0144: an enemy biting its owner's Link stays with it while the owner flags it") {
  // (a) The owner's game says it plain (the old client: no flag for a rooted enemy past its wake): 2's claim moves it.
  {
    OwnerHarness h;
    h.stand(1, 3);
    h.stand(2, 3);
    h.run(4 * kSecond);
    h.clear();
    claims_for(h, 3 * kSecond, {2}, {1});
    REQUIRE(messages_to<HandoverAsk>(h, 1).size() == 1);
    CHECK(messages_to<HandoverAsk>(h, 1)[0] == HandoverAsk{placed(7), 0, 2});
  }
  // (b) The owner flags it every tick (its enemy attacks its Link): no change over 120 s.
  OwnerHarness h;
  h.stand(1, 3);
  h.stand(2, 3);
  h.run(4 * kSecond);
  h.clear();
  claims_for(h, 120 * kSecond, {1, 2}, {});
  CHECK(h.asks() == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));

  // (c) The owner stops (its Link walked off): one change once its fight lock ran out, not before.
  claims_for(h, quiet_config().fight_lock_us - 2 * kSecond, {2}, {1});
  CHECK(h.asks() == 0);
  claims_for(h, 4 * kSecond, {2}, {1});
  REQUIRE(messages_to<HandoverAsk>(h, 1).size() == 1);
  CHECK(messages_to<HandoverAsk>(h, 1)[0] == HandoverAsk{placed(7), 0, 2});
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  // The new owner flags its enemy biting its Link; 1's copy still claims: it stays with 2.
  // (Its game runs it, so it samples it: without one it is a failed hand-over, handover_failed_us.)
  h.receive(2, ObjectSample{0, placed(7), 1, state_at(0, 12)}, kChannelObjectSamples);
  h.clear();
  claims_for(h, 120 * kSecond, {1, 2}, {});
  CHECK(h.asks() == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
}

TEST_CASE("fix-owner-bounce-guard-0144: the owner's enemy attacking another player's body goes to that player") {
  // Issue 150 (docs/objects.md): 1's enemy picks 2's body in 1's game; its attack there does nothing. 1's guard holds
  // its fight flag back (plain present), 2's copy claims: the chase rule hands it to 2 as before the bounce fix.
  OwnerHarness h;
  h.stand(1, 3);
  h.stand(2, 3);
  h.run(4 * kSecond);
  h.clear();
  claims_for(h, 3 * kSecond, {2}, {1});
  REQUIRE(messages_to<HandoverAsk>(h, 1).size() == 1);
  CHECK(messages_to<HandoverAsk>(h, 1)[0] == HandoverAsk{placed(7), 0, 2});
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  // 2's game fights its own Link and flags it; 1's copy still claims: it stays with 2.
  // (Its game runs it, so it samples it: without one it is a failed hand-over, handover_failed_us.)
  h.receive(2, ObjectSample{0, placed(7), 1, state_at(0, 12)}, kChannelObjectSamples);
  h.clear();
  claims_for(h, 120 * kSecond, {1, 2}, {});
  CHECK(h.asks() == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
}

TEST_CASE("report 37: an enemy is not handed back to the player who just gave it up for handover_back_us") {
  OwnerHarness h;
  h.stand(1, 34);
  h.stand(2, 60);
  h.run(4 * kSecond);
  h.receive(2, chasing_in("Field", {placed(7)}), kChannelOwnership);
  h.run(750'000);
  REQUIRE(h.asks() == 1);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  const auto changed = h.now;

  // 1's copy chases 1 now, 2's enemy chases nobody: it would go back after
  // the 5 s cooldown (Revirie's log: P2, P3, P2, P3 ...). It stays with 2.
  h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);  // present, not chasing
  h.receive(1, chasing_in("Field", {placed(7)}), kChannelOwnership);
  h.clear();
  h.run(10 * kSecond);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  CHECK(h.session.stats().handover_back_held > 0);

  // Once handover_back_us has passed since the change, the chase moves it.
  h.run(quiet_config().handover_back_us - (h.now - changed) + kSecond);
  REQUIRE(messages_to<HandoverAsk>(h, 2).size() == 1);
  CHECK(messages_to<HandoverAsk>(h, 2)[0] == HandoverAsk{placed(7), 1, 1});
}

// Report 138 (Revirie's 4-player log): players 1, 2 and 3 in the Field with
// enemy 7, which player 1 owns at x = 0 with life 12.
struct ThreeOwnerHarness : OwnerHarness {
  ThreeOwnerHarness() {
    join(3, "Saria");
    receive(3, present_in("Field", {placed(7)}), kChannelOwnership);
    clear();
  }

  // 1 gives 7 to 2 by a chase; returns the time of the change.
  std::uint64_t give_to_2() {
    receive(2, chasing_in("Field", {placed(7)}), kChannelOwnership);
    run(750'000);
    REQUIRE(messages_to<HandoverAsk>(*this, 1).size() == 1);
    receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
    REQUIRE(session.object_owner(placed(7)) == owned(2, 1));
    receive(2, present_in("Field", {placed(7)}), kChannelOwnership);  // present, not chasing
    clear();
    return now;
  }
};

// A failed hand-over (handover_failed_us): each player's game lists what it has every 2 s, as the hook does; `sampling`
// (0: nobody) also samples enemy 7 once a second, as a standing enemy's owner does.
struct FailedHandoverHarness : ThreeOwnerHarness {
  void play(std::uint64_t us, ConnectionId sampling, std::uint16_t epoch, ConnectionId silent = 0) {
    for (std::uint64_t t = 0; t < us; t += kSecond) {
      if (t % (2 * kSecond) == 0) {
        for (ConnectionId id : {1, 2, 3}) {
          if (id != silent) receive(id, present_in("Field", {placed(7)}), kChannelOwnership);
        }
      }
      if (sampling != 0) {
        receive(sampling, ObjectSample{0, placed(7), epoch, state_at(0, 12)}, kChannelObjectSamples);
      }
      run(kSecond);
    }
  }
};

TEST_CASE("failed hand-over: an owner that lists an enemy and never samples it loses it and is barred") {
  FailedHandoverHarness h;
  h.stand(1, 18);
  h.stand(2, 5);
  h.stand(3, 80);
  h.give_to_2();
  h.play(8 * kSecond, 0, 0);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());  // not before handover_failed_us
  h.play(4 * kSecond, 0, 0);
  REQUIRE(messages_to<HandoverAsk>(h, 2).size() >= 1);
  CHECK(messages_to<HandoverAsk>(h, 2)[0] == HandoverAsk{placed(7), 1, 1});
  CHECK(h.session.stats().handover_failed == 1);
  h.play(2 * kSecond, 0, 0);  // 2 does not answer: it goes on with the last state
  REQUIRE(h.session.object_owner(placed(7)) == owned(1, 2));

  // 1 runs it. 2 stands by it and its copy chases it, but it is not given back while barred.
  h.clear();
  h.receive(2, chasing_in("Field", {placed(7)}), kChannelOwnership);
  h.play(60 * kSecond, 1, 2);
  CHECK(messages_to<HandoverAsk>(h, 1).empty());
  CHECK(h.session.object_owner(placed(7)) == owned(1, 2));
  // The bar is over: the near rule gives it to 2 again.
  h.play(70 * kSecond, 1, 2);
  REQUIRE(messages_to<HandoverAsk>(h, 1).size() >= 1);
  CHECK(messages_to<HandoverAsk>(h, 1)[0] == HandoverAsk{placed(7), 2, 2});
}

TEST_CASE("failed hand-over: a sampled standing enemy, a busy owner and a game that stands still are no failure") {
  SUBCASE("a standing enemy, one sample a second") {
    FailedHandoverHarness h;
    h.stand(2, 5);
    h.give_to_2();
    h.play(30 * kSecond, 2, 1);
    CHECK(h.session.stats().handover_failed == 0);
    CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  }
  SUBCASE("a menu: the time starts again after it") {
    FailedHandoverHarness h;
    h.stand(2, 5);
    h.give_to_2();
    h.play(6 * kSecond, 0, 0);
    h.receive(2, PlayerStatus{0, status::paused}, kChannelSession);
    h.play(4 * kSecond, 0, 0);
    h.receive(2, PlayerStatus{0, 0}, kChannelSession);
    h.play(6 * kSecond, 0, 0);
    CHECK(h.session.stats().handover_failed == 0);
    CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  }
  SUBCASE("no list from it: its game stands still") {
    FailedHandoverHarness h;
    h.stand(2, 5);
    h.give_to_2();
    h.play(30 * kSecond, 0, 0, 2);
    CHECK(h.session.stats().handover_failed == 0);
    CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  }
}

TEST_CASE("failed hand-over: an owner far from the enemy is no failure, the time starts when it is near") {
  FailedHandoverHarness h;
  h.stand(1, 60);
  h.stand(2, 40);
  h.stand(3, 80);
  h.give_to_2();
  h.play(30 * kSecond, 0, 0);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  CHECK(h.session.stats().handover_failed == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  h.stand(1, 14);  // (one near enough to take it)
  h.stand(2, 5);
  h.play(8 * kSecond, 0, 0);
  CHECK(h.session.stats().handover_failed == 0);
  h.play(4 * kSecond, 0, 0);
  CHECK(h.session.stats().handover_failed == 1);
}

TEST_CASE("failed hand-over: a join or a leave inside the time") {
  FailedHandoverHarness h;
  h.stand(1, 15);
  h.stand(2, 5);
  h.stand(3, 18);
  h.give_to_2();
  h.play(5 * kSecond, 0, 0);
  SUBCASE("a player who joined meanwhile can get it") {
    h.join(4, "Ruto");
    h.receive(4, present_in("Field", {placed(7)}), kChannelOwnership);
    h.stand(4, 10);
    h.play(8 * kSecond, 0, 0);
    CHECK(h.session.stats().handover_failed == 1);
    CHECK(h.session.object_owner(placed(7)) == owned(4, 2));
  }
  SUBCASE("the nearest other left: on to the one that is still there") {
    h.session.disconnected(1, h.now);
    h.play(8 * kSecond, 0, 0, 1);
    CHECK(h.session.stats().handover_failed == 1);
    CHECK(h.session.object_owner(placed(7)) == owned(3, 2));
  }
  SUBCASE("the owner left: the next owner has its own time") {
    h.session.disconnected(2, h.now);
    h.play(8 * kSecond, 0, 0, 2);
    CHECK(h.session.stats().handover_failed == 0);
    CHECK(h.session.object_owner(placed(7)) == owned(1, 2));
  }
}

TEST_CASE("failed hand-over: when every game failed, it stays with the nearest player") {
  FailedHandoverHarness h;
  h.stand(1, 15);
  h.stand(2, 5);
  h.stand(3, 18);
  h.give_to_2();
  // 2 -> 1 -> 3, then nobody is left that did not fail; no bar holds then, and the near rule gives it to 2.
  h.play(60 * kSecond, 0, 0);
  CHECK(h.session.stats().handover_failed == 2);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 4));
  // The bars run out, but each game is tried once: no endless round.
  h.play(400 * kSecond, 0, 0);
  CHECK(h.session.stats().handover_failed == 2);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 4));
}

TEST_CASE("failed hand-over: not to a game far from the enemy, which would not run it either") {
  FailedHandoverHarness h;
  h.stand(1, 60);
  h.stand(2, 5);
  h.stand(3, 80);
  h.give_to_2();
  h.play(60 * kSecond, 0, 0);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  // One that walks up to it gets it.
  h.stand(3, 12);
  h.play(3 * kSecond, 0, 0);
  CHECK(h.session.stats().handover_failed == 1);
  CHECK(h.session.object_owner(placed(7)) == owned(3, 2));
}

TEST_CASE("failed hand-over: the bar ends when the new owner failed too, a chase gets the enemy at once") {
  FailedHandoverHarness h;
  h.stand(1, 18);
  h.stand(2, 12);  // (not so much nearer that the near rule acts)
  h.stand(3, 80);
  h.give_to_2();
  h.play(30 * kSecond, 0, 0);  // 2 -> 1, and 1 does not run it either
  REQUIRE(h.session.object_owner(placed(7)) == owned(1, 2));
  h.clear();
  h.receive(2, chasing_in("Field", {placed(7)}), kChannelOwnership);  // 2 came into its room: its game runs it now
  h.run(kSecond);
  REQUIRE(messages_to<HandoverAsk>(h, 1).size() == 1);
  CHECK(messages_to<HandoverAsk>(h, 1)[0] == HandoverAsk{placed(7), 2, 2});
  h.run(kSecond);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 3));
  h.play(30 * kSecond, 2, 3);
  CHECK(h.session.stats().handover_failed == 1);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 3));
}

TEST_CASE("report 138: an enemy that changed owner lately stays with its owner while it stands by it") {
  ThreeOwnerHarness h;
  h.stand(1, 50);
  h.stand(2, 5);  // the new owner fights it
  h.stand(3, 8);
  const auto changed = h.give_to_2();

  // 3's copy chases 3: once the 5 s cooldown is over this used to turn it to
  // 3 (and the next chase to another). Its owner stands by it: it stays.
  h.receive(3, chasing_in("Field", {placed(7)}), kChannelOwnership);
  h.run(10 * kSecond);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  CHECK(h.session.stats().handover_back_held > 0);

  // Its owner walks off: it is no longer the target, the chase moves it.
  h.stand(2, 45);
  h.run(kSecond);
  REQUIRE(messages_to<HandoverAsk>(h, 2).size() == 1);
  CHECK(messages_to<HandoverAsk>(h, 2)[0] == HandoverAsk{placed(7), 1, 3});
  CHECK(h.now - changed < quiet_config().handover_back_us);
}

TEST_CASE("report 138: an enemy is not handed back to any player who gave it up lately, not only the last") {
  ThreeOwnerHarness h;
  h.stand(1, 50);
  h.stand(2, 45);  // far from it: no sticky owner
  h.stand(3, 8);
  const auto first = h.give_to_2();

  h.receive(3, chasing_in("Field", {placed(7)}), kChannelOwnership);
  h.run(6 * kSecond);
  REQUIRE(messages_to<HandoverAsk>(h, 2).size() == 1);
  h.receive(2, HandoverState{0, placed(7), 1, state_at(0, 12)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(3, 2));
  h.receive(3, present_in("Field", {placed(7)}), kChannelOwnership);
  h.stand(3, 45);  // 3 walks off too

  // 1's copy chases 1: 1 gave it up less than handover_back_us ago (it went
  // 1, 2, 3, 1 ... in the 4-player log). Not before handover_back_us.
  h.receive(1, chasing_in("Field", {placed(7)}), kChannelOwnership);
  h.clear();
  const std::uint64_t back = quiet_config().handover_back_us;
  h.run(back - (h.now - first) - kSecond);
  CHECK(messages_to<HandoverAsk>(h, 3).empty());
  h.run(2 * kSecond);
  REQUIRE(messages_to<HandoverAsk>(h, 3).size() == 1);
  CHECK(messages_to<HandoverAsk>(h, 3)[0] == HandoverAsk{placed(7), 2, 1});
}

TEST_CASE("report 138: an owner that lets go gives the enemy to a player who can play, not a paused one") {
  ThreeOwnerHarness h;
  h.stand(1, 0);
  h.stand(2, 3);  // the nearest, but paused
  h.stand(3, 20);
  h.receive(2, PlayerStatus{0, status::paused}, kChannelSession);
  h.clear();
  h.receive(1, present_in("Field", {}), kChannelOwnership);  // 1's game unloads it
  CHECK(h.session.object_owner(placed(7)) == owned(3, 1));

  // Nobody fit left: a paused player still takes it rather than nobody.
  h.receive(3, PlayerStatus{0, status::paused}, kChannelSession);
  h.receive(3, present_in("Field", {}), kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 2));
}

TEST_CASE("enemy survey: an enemy mid-attack (a grab, a hold) is never moved by a chase, capped at 8 s") {
  // (life 12 as the harness's: no life change, so no fight lock)
  {  // its owner's attack runs: 2's chase waits for its end
    OwnerHarness h;
    h.stand(1, 34);
    h.stand(2, 60);
    h.run(4 * kSecond);
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(12, true)}, kChannelObjectSamples);
    h.receive(2, chasing_in("Field", {placed(7)}), kChannelOwnership);
    for (int i = 0; i < 4; ++i) {
      h.receive(1, ObjectSample{0, placed(7), 0, attack_state(12, true)}, kChannelObjectSamples);
      h.run(kSecond);
    }
    CHECK(h.asks() == 0);
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(12, false)}, kChannelObjectSamples);
    h.run(kSecond);
    REQUIRE(h.asks() == 1);
    CHECK(messages_to<HandoverAsk>(h, 1)[0] == HandoverAsk{placed(7), 0, 2});
  }
  {  // an owner that keeps saying "attacking" holds it no longer than attack_hold_max_us
    OwnerHarness h;
    h.stand(1, 34);
    h.stand(2, 60);
    h.run(4 * kSecond);
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(12, true)}, kChannelObjectSamples);
    h.receive(2, chasing_in("Field", {placed(7)}), kChannelOwnership);
    for (int i = 0; i < 7; ++i) {
      h.receive(1, ObjectSample{0, placed(7), 0, attack_state(12, true)}, kChannelObjectSamples);
      h.run(kSecond);
    }
    CHECK(h.asks() == 0);
    for (int i = 0; i < 3; ++i) {
      h.receive(1, ObjectSample{0, placed(7), 0, attack_state(12, true)}, kChannelObjectSamples);
      h.run(kSecond);
    }
    CHECK(h.asks() == 1);
  }
}

TEST_CASE("issue 101: a chase shorter than 500 ms, or one the owner's enemy shares, moves nothing") {
  {
    OwnerHarness h;
    h.stand(1, 34);
    h.stand(2, 60);
    h.receive(2, chasing_in("Field", {placed(7)}), kChannelOwnership);
    h.run(250'000);
    h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
    h.run(4 * kSecond);
    CHECK(h.asks() == 0);
  }
  {
    // Both games' enemies chase their own Link: the owner's report is a fight.
    OwnerHarness h;
    h.stand(1, 3);
    h.stand(2, 4);
    h.receive(1, chasing_in("Field", {placed(7)}), kChannelOwnership);
    h.receive(2, chasing_in("Field", {placed(7)}), kChannelOwnership);
    h.run(4 * kSecond);
    CHECK(h.asks() == 0);
    CHECK(h.session.object_in_fight(placed(7), h.now));
  }
  {
    // A chaser that unloaded it is not given it.
    OwnerHarness h;
    h.stand(1, 34);
    h.stand(2, 60);
    h.receive(2, chasing_in("Field", {placed(7)}), kChannelOwnership);
    h.receive(2, present_in("Field", {}), kChannelOwnership);
    h.run(4 * kSecond);
    CHECK(h.asks() == 0);
  }
}

TEST_CASE("issue 101: a chase of a group's part moves the root, and the part with it") {
  OwnerHarness h;
  h.receive(1, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
  h.receive(2, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(8), placed(7), 0}}}, kChannelOwnership);
  h.stand(1, 34);
  h.stand(2, 60);
  h.clear();
  ObjectPresent p = present_in("Field", {placed(7), placed(8)});
  p.objects[1].flags = object_presence::targeting;
  h.receive(2, p, kChannelOwnership);
  h.run(750'000);
  auto asks = messages_to<HandoverAsk>(h, 1);
  REQUIRE(asks.size() == 1);
  CHECK(asks[0] == HandoverAsk{placed(7), 0, 2});
  // The owner does not answer: the root moves, then the part follows it.
  h.run(kSecond);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  asks = messages_to<HandoverAsk>(h, 1);
  REQUIRE(asks.size() == 2);
  CHECK(asks[1] == HandoverAsk{placed(8), 0, 2});
}

TEST_CASE("issue 101: a hit where the hitter's copy stands, far from the owner's enemy, takes it") {
  {
    OwnerHarness h;
    h.stand(1, 34);
    h.stand(2, 60);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 1, 1, Vec3{59, 0, 1}}, kChannelOwnership);
    CHECK(h.asks() == 1);
  }
  {
    // Without where it hit, 2 is 60 m from the owner's enemy: nothing moves.
    OwnerHarness h;
    h.stand(1, 34);
    h.stand(2, 60);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 1, 1, {}, {}}, kChannelOwnership);
    CHECK(h.asks() == 0);
  }
  {
    // The owner fighting its own enemy near it keeps it.
    OwnerHarness h;
    h.stand(1, 3);
    h.stand(2, 30);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 1, 1, Vec3{29, 0, 0}}, kChannelOwnership);
    CHECK(h.asks() == 0);
  }
}

TEST_CASE("a kill by the old owner that crossed the hand-over still counts, for 2 s") {
  OwnerHarness h;
  h.stand(1, 50);
  h.stand(2, 5);
  h.run(3'250'000);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 1)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.clear();
  SUBCASE("in time") {
    h.receive(1, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {1, 2, 3}}, kChannelOwnership);
    CHECK(messages_to<ObjectRemove>(h, 2) ==
          std::vector<ObjectRemove>{{1, placed(7), 1, RemoveReason::dead, {1, 2, 3}}});
    CHECK(h.session.object_owner(placed(7)) == owned(0, 1));
    CHECK(h.session.stats().late_removes == 1);
  }
  SUBCASE("too late, or not a kill") {
    h.receive(1, ObjectRemove{0, placed(7), 0, RemoveReason::gone, {}}, kChannelOwnership);
    h.run(2'250'000);
    h.receive(1, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {}}, kChannelOwnership);
    CHECK(messages_to<ObjectRemove>(h, 2).empty());
    CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
    CHECK(h.session.stats().object_refused == 2);
  }
}

TEST_CASE("fix-lost-kill-split-0143: a kill from an owner before two changes of owner dies for all, in the window") {
  SessionConfig config = quiet_config();
  // The test's changes go by the near rule, ~11 s apart (its hold after a change): the window is widened to hold
  // both. In a game they come faster (a stun, a boss hit, the next owner leaving: the case below).
  config.late_remove_us = 15'000'000;
  OwnerHarness h(config);
  h.join(3, "Saria");
  h.receive(3, present_in("Field", {placed(7)}), kChannelOwnership);
  h.stand(1, 50);
  h.stand(2, 5);
  h.stand(3, 90);
  h.run(3'250'000);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  // 2 walks off, 3 comes near: the second change.
  h.clear();
  h.stand(2, 90);
  h.stand(3, 5);
  std::uint64_t waited = 0;
  while (messages_to<HandoverAsk>(h, 2).empty() && waited < 12'000'000) {
    h.run(250'000);
    waited += 250'000;
  }
  REQUIRE(messages_to<HandoverAsk>(h, 2).size() == 1);
  h.receive(2, HandoverState{0, placed(7), 1, state_at(0, 12)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(3, 2));
  h.clear();
  SUBCASE("in the window: dead for everyone") {
    h.receive(1, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {1, 2, 3}}, kChannelOwnership);
    CHECK(messages_to<ObjectRemove>(h, 3) ==
          std::vector<ObjectRemove>{{1, placed(7), 2, RemoveReason::dead, {1, 2, 3}}});
    CHECK(messages_to<ObjectRemove>(h, 2).size() == 1);
    CHECK(h.session.object_owner(placed(7)) == owned(0, 2));
    CHECK(h.session.stats().late_removes == 1);
    // Removed already: a second one is refused.
    h.receive(2, ObjectRemove{0, placed(7), 1, RemoveReason::dead, {}}, kChannelOwnership);
    CHECK(h.session.stats().late_removes == 1);
    CHECK(h.session.stats().object_refused == 1);
  }
  SUBCASE("outside it, or not a kill: refused and counted") {
    h.receive(1, ObjectRemove{0, placed(7), 0, RemoveReason::gone, {}}, kChannelOwnership);
    h.run(15'250'000);
    h.receive(1, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {}}, kChannelOwnership);
    CHECK(messages_to<ObjectRemove>(h, 3).empty());
    CHECK(h.session.object_owner(placed(7)) == owned(3, 2));
    CHECK(h.session.stats().object_refused == 2);
    CHECK(h.session.stats().late_removes == 0);
  }
}

TEST_CASE("fix-lost-kill-split-0143: a kill from the old owner after its next owner left (no owner set) dies for all") {
  OwnerHarness h;
  h.stand(1, 50);
  h.stand(2, 5);
  h.run(3'250'000);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.session.disconnected(2, h.now);
  h.clear();
  h.receive(1, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {}}, kChannelOwnership);
  CHECK(h.session.stats().late_removes == 1);
  CHECK(h.session.stats().object_refused == 0);
}

TEST_CASE("fix-lost-kill-split-0143: a hitter's kill claim after its resends dies for all, only after its own hit") {
  OwnerHarness h;
  h.stand(1, 5);
  h.stand(2, 6);
  h.clear();
  SUBCASE("no hit of its own: refused") {
    h.receive(2, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {}}, kChannelOwnership);
    CHECK(messages_to<ObjectRemove>(h, 1).empty());
    CHECK(h.session.stats().object_refused == 1);
    CHECK(h.session.stats().kill_claims == 0);
  }
  SUBCASE("its hit, then the claim: the owner's enemy dies too") {
    h.receive(2, Damage{0, placed(7), 0, 4, 1, {}, {}}, kChannelOwnership);
    h.run(3'000'000);
    h.clear();
    h.receive(2, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {4, 5, 6}}, kChannelOwnership);
    CHECK(messages_to<ObjectRemove>(h, 1) ==
          std::vector<ObjectRemove>{{2, placed(7), 0, RemoveReason::dead, {4, 5, 6}}});
    CHECK(h.session.object_owner(placed(7)) == owned(0, 0));
    CHECK(h.session.stats().kill_claims == 1);
  }
  SUBCASE("its hit too long before: refused, and a stale non-death remove too") {
    h.receive(2, Damage{0, placed(7), 0, 4, 1, {}, {}}, kChannelOwnership);
    h.run(5'250'000);
    h.clear();
    h.receive(2, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {}}, kChannelOwnership);
    h.receive(2, ObjectRemove{0, placed(7), 0, RemoveReason::gone, {}}, kChannelOwnership);
    CHECK(messages_to<ObjectRemove>(h, 1).empty());
    CHECK(h.session.stats().object_refused == 2);
    CHECK(h.session.stats().kill_claims == 0);
  }
}

TEST_CASE("fix-lost-kill-split-0143: no kill claim on an enemy a Villain holds (Heroes vs Villains)") {
  SessionConfig config = quiet_config();
  OwnerHarness h(config);  // player 1 (the host) owns enemy 7 in the Field
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);
  hv_start(h, {1, 2});
  h.stand(2, 2);
  h.receive(2, PossessAsk{0, placed(7), "Enemy_Stalchild", {0, 0, 0}, 12}, kChannelSession);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.run(3 * kSecond);  // past late_remove_us: the host's give-up no longer counts
  h.receive(1, Damage{0, placed(7), 1, 4, 1, {}, {}}, kChannelOwnership);
  h.clear();
  h.receive(1, ObjectRemove{0, placed(7), 1, RemoveReason::dead, {}}, kChannelOwnership);
  CHECK(messages_to<ObjectRemove>(h, 2).empty());
  CHECK(h.session.stats().kill_claims == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
}

TEST_CASE("an owner that is loading, paused 2 s or dead gives up an enemy in its fight (fight_owner_*)") {
  OwnerHarness h;
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // a fight
  SUBCASE("loading") {
    h.receive(1, PlayerStatus{0, status::loading}, kChannelSession);
    h.run(250'000);
    CHECK(h.asks() == 1);
  }
  SUBCASE("paused") {
    h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
    h.run(1'750'000);
    CHECK(h.asks() == 0);
    h.run(500'000);
    CHECK(h.asks() == 1);
  }
  SUBCASE("a pause that ends in time") {
    h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
    h.run(1'500'000);
    h.receive(1, PlayerStatus{0, 0}, kChannelSession);
    h.run(5 * kSecond);
    CHECK(h.asks() == 0);
  }
  SUBCASE("dead") {
    h.receive(1, PlayerStatus{0, status::dead}, kChannelSession);
    h.run(250'000);
    CHECK(h.asks() == 1);  // at once: a dead owner's enemy fights nobody
  }
  SUBCASE("nobody else can play: it stays") {
    h.receive(2, PlayerStatus{0, status::paused}, kChannelSession);
    h.receive(1, PlayerStatus{0, status::loading}, kChannelSession);
    h.run(kSecond);
    CHECK(h.asks() == 0);
  }
}

TEST_CASE("out of a fight an owner paused 6 s or dead 10 s gives it up") {
  OwnerHarness h;
  h.run(61 * kSecond);  // the harness's first sample's fight over
  REQUIRE_FALSE(h.session.object_in_fight(placed(7), h.now));
  SUBCASE("paused") {
    h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
    h.run(5'750'000);
    CHECK(h.asks() == 0);
    h.run(500'000);
    CHECK(h.asks() == 1);
  }
  SUBCASE("dead") {
    h.receive(1, PlayerStatus{0, status::dead}, kChannelSession);
    h.run(9'750'000);
    CHECK(h.asks() == 0);
    h.run(500'000);
    CHECK(h.asks() == 1);
  }
}

TEST_CASE("a paused player is not given an enemy by the distance rule") {
  OwnerHarness h;
  h.stand(1, 50);
  h.stand(2, 5);
  h.receive(2, PlayerStatus{0, status::paused}, kChannelSession);
  h.run(5 * kSecond);
  CHECK(h.asks() == 0);
}

TEST_CASE("when the owner leaves, the nearest player who has it takes it") {
  OwnerHarness h;
  h.join(3, "Saria");
  h.receive(3, present_in("Field", {placed(7)}), kChannelOwnership);
  h.stand(2, 40);
  h.stand(3, 4);
  h.session.disconnected(1, h.now);
  CHECK(h.session.object_owner(placed(7)) == owned(3, 1));
}

TEST_CASE("a group: the parts follow the root's owner and share its fight") {
  OwnerHarness h;
  h.receive(1, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
  h.receive(2, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
  h.clear();
  h.receive(1, ObjectGroup{0, {{placed(8), placed(7), 0}}}, kChannelOwnership);
  const std::uint32_t group = h.session.object_group(placed(7)).value_or(0);
  CHECK(group != 0);
  CHECK(h.session.object_group(placed(8)) == group);
  CHECK(h.session.stats().group_links == 1);
  // Everyone in the scene learns the group of both; the message is not relayed.
  CHECK(messages_to<ObjectOwner>(h, 2) ==
        std::vector<ObjectOwner>{{placed(7), 1, 0, group}, {placed(8), 1, 0, group}});
  CHECK(messages_to<ObjectGroup>(h, 2).empty());

  // A hit on the part is the root's fight; it does not move the part alone.
  h.stand(1, 50);
  h.stand(2, 2);
  h.receive(1, ObjectSample{0, placed(8), 0, state_at(0, 5)}, kChannelObjectSamples);
  h.clear();
  h.receive(2, Damage{0, placed(8), 0, 1, 1, {}, {}}, kChannelOwnership);
  CHECK(h.asks() == 0);
  CHECK(h.session.object_in_fight(placed(7), h.now));

  // The root moves (its owner is loading): the part is asked for next.
  h.receive(1, PlayerStatus{0, status::loading}, kChannelSession);
  h.clear();
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  h.clear();
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(8), 0, 2}});
  h.receive(1, HandoverState{0, placed(8), 0, state_at(0, 5)}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  CHECK(h.session.object_owner(placed(8)) == owned(2, 1));
  CHECK(messages_to<ObjectOwner>(h, 1).back() == ObjectOwner{placed(8), 2, 1, group});
}

TEST_CASE("group entries that make no sense are turned away, a root's root is the group's") {
  OwnerHarness h;
  h.receive(1, present_in("Field", {placed(7), placed(8), placed(9)}), kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(8), placed(7), 0}}}, kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(8), 0}}}, kChannelOwnership);    // a loop
  h.receive(1, ObjectGroup{0, {{placed(9), placed(55), 0}}}, kChannelOwnership);   // no such root
  h.receive(2, ObjectGroup{0, {{placed(9), placed(7), 0}}}, kChannelOwnership);    // not loaded by 2
  CHECK(h.session.stats().group_refused == 3);
  CHECK(h.session.stats().dropped() == 3);
  h.receive(1, ObjectGroup{0, {{placed(9), placed(8), 0}}}, kChannelOwnership);    // 8 follows 7
  CHECK(h.session.object_group(placed(9)) == h.session.object_group(placed(7)));
  // An entry naming itself leaves the group; a forgotten root frees its parts.
  h.receive(1, ObjectGroup{0, {{placed(9), placed(9), 0}}}, kChannelOwnership);
  CHECK(h.session.object_group(placed(9)) == 0u);
  h.receive(1, present_in("Field", {placed(8), placed(9)}), kChannelOwnership);
  h.receive(2, present_in("Field", {}), kChannelOwnership);
  CHECK_FALSE(h.session.object_owner(placed(7)).has_value());
  CHECK(h.session.object_group(placed(8)) == 0u);
}

TEST_CASE("a player entering a scene later gets the spawns still alive in it") {
  OwnerHarness h;
  const ObjectId stalchild{ObjectKind::made, 1, 1};
  const ObjectId dead{ObjectKind::made, 1, 2};
  const ObjectId arrow{ObjectKind::made, 1, 3};
  h.receive(1, ObjectSpawn{0, stalchild, "Enemy_Stalchild", 0, state_at(3, 2)}, kChannelOwnership);
  h.receive(1, ObjectSpawn{0, dead, "Enemy_Stalchild", 0, state_at(3, 2)}, kChannelOwnership);
  h.receive(1, ObjectSpawn{0, arrow, "NormalArrow", object_spawn::projectile, state_at(3, 1)},
            kChannelOwnership);
  h.receive(1, ObjectSpawn{0, placed(7), "Enemy_Skulltula_Gold", 0, state_at(0, 12)},
            kChannelOwnership);
  h.receive(1, ObjectSample{0, stalchild, 0, state_at(4, 2)}, kChannelObjectSamples);
  h.receive(1, ObjectRemove{0, dead, 0, RemoveReason::dead, {}}, kChannelOwnership);

  h.join(3, "Saria");
  h.clear();
  h.receive(3, standing("Field", 0), kChannelPlayerSamples);
  CHECK(messages_to<ObjectSpawn>(h, 3).empty());  // not before its game lists the scene
  h.receive(3, present_in("Field", {}), kChannelOwnership);
  CHECK(messages_to<ObjectSpawn>(h, 3) ==
        std::vector<ObjectSpawn>{
            {1, placed(7), "Enemy_Skulltula_Gold", object_spawn::settled, state_at(0, 12)},
            {1, stalchild, "Enemy_Stalchild", object_spawn::settled, state_at(4, 2)},  // where it is now
            // design-farore-puppet: every spawn sent again says it is not new (settled).
            {1, arrow, "NormalArrow", object_spawn::projectile | object_spawn::settled, state_at(3, 1)}});
  CHECK(h.session.stats().spawns_replayed == 3);
  // Once: the next list brings nothing, and its maker never gets its own.
  h.clear();
  h.receive(3, present_in("Field", {}), kChannelOwnership);
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  CHECK(messages_to<ObjectSpawn>(h, 3).empty());
  CHECK(messages_to<ObjectSpawn>(h, 1).empty());
}

namespace {
// Three players and the entry state's switch (design-sync-all-0152 S5).
struct EntryHarness : Harness {
  static SessionConfig with(bool on) {
    SessionConfig config;
    config.entry_state = on;
    return config;
  }
  explicit EntryHarness(bool on) : Harness(with(on)) {
    join(1, "Link");
    join(2, "Zelda");
    join(3, "Saria");
    clear();
  }
};
}  // namespace

TEST_CASE("design-sync-all-0152 S5: a player who comes to an object gets its state in the news of its owner") {
  EntryHarness h(true);
  const auto at = [](float x, std::int32_t life, std::uint64_t t) {
    ObjectState s = state_at(x, life);
    s.time.server_time_us = t;
    return s;
  };
  h.receive(1, present_in("Graveyard", {placed(7), placed(8), placed(9)}), kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, at(4, 9, 1'100'000)}, kChannelObjectSamples);
  h.receive(1, ObjectSample{0, placed(8), 0, at(6, 12, 1'100'000)}, kChannelObjectSamples);
  h.clear();
  SUBCASE("in one message, once: none for one not sampled yet, none for its owner or a player not there") {
    h.receive(2, present_in("Graveyard", {placed(7), placed(9)}), kChannelOwnership);
    CHECK(messages_to<ObjectOwner>(h, 2) ==
          std::vector<ObjectOwner>{{placed(7), 1, 0, 0, at(4, 9, 1'100'000)}, {placed(9), 1, 0, 0}});
    CHECK(messages_to<ObjectSample>(h, 2).empty());
    CHECK(messages_to<ObjectOwner>(h, 1).empty());
    CHECK(messages_to<ObjectOwner>(h, 3).empty());
    CHECK(h.session.stats().samples_replayed == 1);
    h.clear();
    h.receive(2, present_in("Graveyard", {placed(7), placed(9)}), kChannelOwnership);
    CHECK(messages_to<ObjectOwner>(h, 2).empty());
    // The first sample of the one not sampled goes to everybody there, as any.
    h.receive(1, ObjectSample{0, placed(9), 0, at(1, 12, 1'200'000)}, kChannelObjectSamples);
    CHECK(messages_to<ObjectSample>(h, 2).size() == 1);
  }
  SUBCASE("the scene loaded again with no scene change: again, once, its owner's own reload: no state") {
    h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
    for (const ConnectionId id : {2, 1}) {
      h.receive(id, PlayerStatus{0, status::loading}, kChannelSession);
      h.receive(id, PlayerStatus{0, 0}, kChannelSession);
      h.clear();
      h.receive(id, present_in("Graveyard", {placed(7)}), kChannelOwnership);
      const auto told = messages_to<ObjectOwner>(h, id);
      REQUIRE(told.size() == 1);
      CHECK(told[0].state.has_value() == (id == 2));
    }
  }
  SUBCASE("a boss and its part: where they stand, their life and animation, nothing to act on") {
    for (const std::uint64_t n : {7, 8}) {
      ObjectState s = at(4, 9, 1'200'000);
      s.rotation = Quat{0, 1, 0, 0};
      s.velocity = Vec3{1, 0, 0};
      s.animation = Animation{"Wait", 3.0f, 1.0f};
      s.bsa = BossBsa{2, 7, std::nullopt, {}};
      s.orders = BossOrders{2, {{2, 7, {}}}};
      s.shots = BossShots{1, {{1, "Shot", {1, 2, 3}}}};
      s.actor = 5;
      h.receive(1, ObjectSample{0, placed(n), 0, s}, kChannelObjectSamples);
    }
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}, {placed(8), placed(7), 0}}},
              kChannelOwnership);
    h.receive(2, present_in("Graveyard", {placed(7), placed(8)}), kChannelOwnership);
    ObjectState place;
    place.time.server_time_us = 1'200'000;
    place.position = state_at(4, 9).position;
    place.life = state_at(4, 9).life;
    place.rotation = Quat{0, 1, 0, 0};
    place.animation = Animation{"Wait", 3.0f, 1.0f};
    place.actor = 5;
    const auto told = messages_to<ObjectOwner>(h, 2);
    REQUIRE(told.size() == 2);
    for (const ObjectOwner& o : told) CHECK(o.state == place);
  }
  SUBCASE("a dying one: none, what was said once stays out") {
    ObjectState s = at(4, 9, 1'200'000);
    s.strike = ObjectStrike{};
    s.strike->seq = 3;
    h.receive(1, ObjectSample{0, placed(7), 0, s}, kChannelObjectSamples);
    h.receive(1, ObjectSample{0, placed(8), 0, at(6, 0, 1'200'000)}, kChannelObjectSamples);
    h.receive(2, present_in("Graveyard", {placed(7), placed(8)}), kChannelOwnership);
    const auto told = messages_to<ObjectOwner>(h, 2);
    REQUIRE(told.size() == 2);
    CHECK(told[0].state == at(4, 9, 1'200'000));
    CHECK_FALSE(told[1].state);
  }
  SUBCASE("after its owner left: not the old owner's, then the new owner's with its epoch") {
    h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
    h.receive(1, standing("Kakariko", 0), kChannelPlayerSamples);
    REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
    h.clear();
    h.receive(3, present_in("Graveyard", {placed(7)}), kChannelOwnership);
    CHECK(messages_to<ObjectOwner>(h, 3) == std::vector<ObjectOwner>{{placed(7), 2, 1, 0}});
    h.receive(3, present_in("Graveyard", {}), kChannelOwnership);
    h.receive(2, ObjectSample{0, placed(7), 1, at(5, 9, 1'300'000)}, kChannelObjectSamples);
    h.clear();
    h.receive(3, present_in("Graveyard", {placed(7)}), kChannelOwnership);
    CHECK(messages_to<ObjectOwner>(h, 3) ==
          std::vector<ObjectOwner>{{placed(7), 2, 1, 0, at(5, 9, 1'300'000)}});
  }
  SUBCASE("no more than 256 states a second to one player: the owner of every object is told all the same") {
    std::vector<ObjectId> all;
    for (std::uint64_t n = 100; n < 400; ++n) all.push_back(placed(n));
    h.receive(1, present_in("Graveyard", all), kChannelOwnership);
    for (const ObjectId& o : all) {
      h.receive(1, ObjectSample{0, o, 0, at(1, 12, 1'200'000)}, kChannelObjectSamples);
    }
    h.clear();
    h.receive(2, present_in("Graveyard", all), kChannelOwnership);
    const auto told = messages_to<ObjectOwner>(h, 2);
    CHECK(told.size() == 300);
    CHECK(std::count_if(told.begin(), told.end(), [](const ObjectOwner& o) { return o.state.has_value(); }) == 256);
  }
}

// (LICHII_COOP_ENTRY_STATE=0: as before design-sync-all-0152 S5.)
TEST_CASE("design-sync-smoothness-0152 P6: a player who comes to an object gets its owner's newest sample at once") {
  EntryHarness h(false);
  const auto at = [](float x, std::int32_t life, std::uint64_t t) {
    ObjectState s = state_at(x, life);
    s.time.server_time_us = t;
    return s;
  };
  h.receive(1, present_in("Graveyard", {placed(7), placed(8), placed(9)}), kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, at(1, 12, 1'000'000)}, kChannelObjectSamples);
  h.receive(1, ObjectSample{0, placed(7), 0, at(4, 9, 1'100'000)}, kChannelObjectSamples);
  h.receive(1, ObjectSample{0, placed(8), 0, at(6, 12, 1'100'000)}, kChannelObjectSamples);
  h.clear();
  SUBCASE("one for each listed object, after its owner, with its own stamp, none for the unlisted or unsampled") {
    h.receive(2, present_in("Graveyard", {placed(7), placed(9)}), kChannelOwnership);
    CHECK(messages_to<ObjectSample>(h, 2) == std::vector<ObjectSample>{{1, placed(7), 0, at(4, 9, 1'100'000)}});
    std::size_t owner_at = 0, sample_at = 0;
    const auto to2 = h.to(2);
    for (std::size_t i = 0; i < to2.size(); ++i) {
      if (const auto* o = std::get_if<ObjectOwner>(&to2[i].message); o && o->id == placed(7)) owner_at = i;
      if (std::holds_alternative<ObjectSample>(to2[i].message)) {
        sample_at = i;
        CHECK(to2[i].channel == kChannelObjectSamples);
      }
    }
    CHECK(owner_at < sample_at);
    CHECK(messages_to<ObjectSample>(h, 1).empty());  // never its owner
    CHECK(messages_to<ObjectSample>(h, 3).empty());
    CHECK(h.session.stats().samples_replayed == 1);
    // Once: the same list again brings nothing; one loaded later brings its own.
    h.clear();
    h.receive(2, present_in("Graveyard", {placed(7), placed(9)}), kChannelOwnership);
    CHECK(messages_to<ObjectSample>(h, 2).empty());
    h.receive(2, present_in("Graveyard", {placed(7), placed(8), placed(9)}), kChannelOwnership);
    CHECK(messages_to<ObjectSample>(h, 2) == std::vector<ObjectSample>{{1, placed(8), 0, at(6, 12, 1'100'000)}});
  }
  SUBCASE("the scene loaded again with no scene change: its owner and its sample again, once") {
    h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
    h.receive(2, PlayerStatus{0, status::loading}, kChannelSession);
    h.receive(2, PlayerStatus{0, 0}, kChannelSession);
    h.clear();
    h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
    CHECK(messages_to<ObjectOwner>(h, 2) == std::vector<ObjectOwner>{{placed(7), 1, 0, 0}});
    CHECK(messages_to<ObjectSample>(h, 2).size() == 1);
    h.clear();
    h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
    CHECK(messages_to<ObjectSample>(h, 2).empty());
  }
  SUBCASE("their owner loads the scene again: told at once that they are still its own, no sample") {
    h.receive(1, PlayerStatus{0, status::loading}, kChannelSession);
    h.receive(1, PlayerStatus{0, 0}, kChannelSession);
    h.clear();
    h.receive(1, present_in("Graveyard", {placed(7), placed(8), placed(9)}), kChannelOwnership);
    CHECK(messages_to<ObjectOwner>(h, 1) ==
          std::vector<ObjectOwner>{{placed(7), 1, 0, 0}, {placed(8), 1, 0, 0}, {placed(9), 1, 0, 0}});
    CHECK(messages_to<ObjectSample>(h, 1).empty());
    h.clear();
    h.receive(1, present_in("Graveyard", {placed(7), placed(8), placed(9)}), kChannelOwnership);
    CHECK(messages_to<ObjectOwner>(h, 1).empty());
  }
  SUBCASE("a dead or a dying one: none") {
    h.receive(1, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(8), 0, at(6, 0, 1'200'000)}, kChannelObjectSamples);
    h.receive(2, present_in("Graveyard", {placed(7), placed(8)}), kChannelOwnership);
    CHECK(messages_to<ObjectSample>(h, 2).empty());
  }
  SUBCASE("a boss: none") {
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
    CHECK(messages_to<ObjectSample>(h, 2).empty());
  }
  SUBCASE("what was said once for who was there stays out") {
    ObjectState s = at(4, 9, 1'200'000);
    s.strike = ObjectStrike{};
    s.strike->seq = 3;
    h.receive(1, ObjectSample{0, placed(7), 0, s}, kChannelObjectSamples);
    h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
    CHECK(messages_to<ObjectSample>(h, 2) == std::vector<ObjectSample>{{1, placed(7), 0, at(4, 9, 1'200'000)}});
  }
  SUBCASE("after a change of owner: the old owner's is not given, the new owner's is, with its epoch") {
    h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
    h.receive(1, standing("Kakariko", 0), kChannelPlayerSamples);  // its owner leaves the scene
    REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
    h.clear();
    h.receive(3, present_in("Graveyard", {placed(7)}), kChannelOwnership);
    CHECK(messages_to<ObjectSample>(h, 3).empty());
    h.receive(3, present_in("Graveyard", {}), kChannelOwnership);
    h.receive(2, ObjectSample{0, placed(7), 1, at(5, 9, 1'300'000)}, kChannelObjectSamples);
    h.clear();
    h.receive(3, present_in("Graveyard", {placed(7)}), kChannelOwnership);
    CHECK(messages_to<ObjectSample>(h, 3) == std::vector<ObjectSample>{{2, placed(7), 1, at(5, 9, 1'300'000)}});
  }
  SUBCASE("a list that flips is given no more than the window's worth") {
    for (int i = 0; i < 400; ++i) {
      h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
      h.receive(2, present_in("Graveyard", {}), kChannelOwnership);
    }
    CHECK(h.session.stats().samples_replayed <= 256);
  }
}

TEST_CASE("fix-trial-down-adult-0152: a load that ends in the scene it began in gets the scene's spawns again") {
  // Owner 12-20: player two, downed in the Trial, was made adult by the Adult Link pick, which reloads the arena it is
  // in. Its game forgot every copy with the load; its scene name never changed, so it never saw the wave again.
  OwnerHarness h;
  const ObjectId tektite{ObjectKind::made, 1, 1};
  h.receive(1, present_in("BarinadeStage", {}), kChannelOwnership);
  h.receive(1, ObjectSpawn{0, tektite, "Enemy_Tektite_Red", 0, state_at(3, 2)}, kChannelOwnership);
  h.receive(2, present_in("BarinadeStage", {}), kChannelOwnership);
  CHECK(messages_to<ObjectSpawn>(h, 2).size() == 1);  // the entry's own replay
  h.clear();
  SUBCASE("a reload of the same scene: sent again once, at its next list") {
    h.receive(2, PlayerStatus{0, status::loading}, kChannelSession);
    h.receive(2, present_in("BarinadeStage", {}), kChannelOwnership);  // a list while still loading: not yet
    CHECK(messages_to<ObjectSpawn>(h, 2).empty());
    h.receive(2, PlayerStatus{0, 0}, kChannelSession);
    CHECK(messages_to<ObjectSpawn>(h, 2).empty());  // not before its game lists the scene again
    h.receive(2, present_in("BarinadeStage", {}), kChannelOwnership);
    CHECK(messages_to<ObjectSpawn>(h, 2) ==
          std::vector<ObjectSpawn>{{1, tektite, "Enemy_Tektite_Red", object_spawn::settled, state_at(3, 2)}});
    CHECK(h.session.stats().same_scene_reloads == 1);
    h.clear();
    h.receive(2, present_in("BarinadeStage", {}), kChannelOwnership);
    CHECK(messages_to<ObjectSpawn>(h, 2).empty());  // once
    CHECK(messages_to<ObjectSpawn>(h, 1).empty());  // its maker never gets its own
  }
  SUBCASE("a load into another scene: that scene's entry alone, no second replay") {
    h.receive(2, PlayerStatus{0, status::loading}, kChannelSession);
    h.receive(2, present_in("Field", {}), kChannelOwnership);
    h.receive(2, PlayerStatus{0, 0}, kChannelSession);
    h.receive(2, present_in("Field", {}), kChannelOwnership);
    CHECK(messages_to<ObjectSpawn>(h, 2).empty());  // nothing alive in Field
    CHECK(h.session.stats().same_scene_reloads == 0);
  }
  SUBCASE("a load into another scene whose status ends before the new scene is named: no reload counted") {
    // The sampler sends the cleared status just before the first sample of the new scene.
    h.receive(2, PlayerStatus{0, status::loading}, kChannelSession);
    h.receive(2, PlayerStatus{0, 0}, kChannelSession);
    h.receive(2, present_in("Field", {}), kChannelOwnership);
    CHECK(messages_to<ObjectSpawn>(h, 2).empty());  // nothing alive in Field
    CHECK(h.session.stats().same_scene_reloads == 0);
    h.receive(2, present_in("BarinadeStage", {}), kChannelOwnership);  // back: the entry's replay, once
    CHECK(messages_to<ObjectSpawn>(h, 2).size() == 1);
  }
  SUBCASE("other status bits (a pause) are no load") {
    h.receive(2, PlayerStatus{0, status::paused}, kChannelSession);
    h.receive(2, PlayerStatus{0, 0}, kChannelSession);
    h.receive(2, present_in("BarinadeStage", {}), kChannelOwnership);
    CHECK(messages_to<ObjectSpawn>(h, 2).empty());
    CHECK(h.session.stats().same_scene_reloads == 0);
  }
}

TEST_CASE("a game welcomed later as the same player number shares its enemies while the earlier game's live on "
          "(fix-made-id-restart-clash-0153)") {
  std::vector<std::string> lines;
  SessionConfig config;
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  Harness h(config);
  const auto clashes = [&lines] {
    return std::count_if(lines.begin(), lines.end(),
                         [](const std::string& l) { return l.find("made spawn refused: ") != std::string::npos; });
  };
  const auto stalchild = [](std::uint64_t number) {
    return ObjectSpawn{0, ObjectId{ObjectKind::made, 2, number}, "Enemy_Stalchild", 0, state_at(3, 2)};
  };
  h.join(1, "Link");
  const auto welcome_time = [&h](ConnectionId id) {
    h.connect(id);
    Hello hello = hello_from("Zelda");
    hello.previous_number = 2;
    h.receive(id, hello, kChannelSession);
    const auto welcomes = messages_to<Welcome>(h, id);
    REQUIRE(welcomes.size() == 1);
    REQUIRE(welcomes[0].player_number == 2);
    return welcomes[0].server_time_us;
  };
  // What a game counts from (Sync::SetMadeBase, lichii/hook/coop_objects_sync.h).
  const std::uint64_t old_base = welcome_time(2) >> 15;
  h.join(3, "Saria");
  h.receive(3, present_in("Graveyard", {}), kChannelOwnership);
  h.receive(1, present_in("HyruleField", {}), kChannelOwnership);
  h.receive(2, present_in("HyruleField", {}), kChannelOwnership);
  std::vector<ObjectId> left;
  for (std::uint64_t n = 1; n <= 5; ++n) {
    h.receive(2, stalchild(old_base + n), kChannelOwnership);
    left.push_back(stalchild(old_base + n).id);
  }
  h.receive(1, present_in("HyruleField", left), kChannelOwnership);
  h.session.disconnected(2, h.now);
  h.collect();
  for (const ObjectId& oid : left) {
    const auto owner = h.session.object_owner(oid);
    REQUIRE(owner);
    REQUIRE(owner->first == 1);
  }

  // Started again: the same number, a later WELCOME. Its first new enemy, in another scene, is taken and relayed.
  h.now += 1'000'000;
  const std::uint64_t base = welcome_time(4) >> 15;
  CHECK(base > old_base + 5);
  h.receive(4, present_in("Graveyard", {}), kChannelOwnership);
  h.clear();
  const std::uint64_t refused = h.session.stats().object_refused;
  h.receive(4, stalchild(base + 1), kChannelOwnership);
  CHECK(h.session.stats().object_refused == refused);
  REQUIRE(messages_to<ObjectSpawn>(h, 3).size() == 1);
  CHECK(h.session.object_owner(stalchild(base + 1).id) == owned(2, 0));
  CHECK(h.session.object_owner(left[0]).has_value());  // the leftover lives
  CHECK(clashes() == 0);

  // A number the server still has is refused as before, and the host's log says so, once a minute at most.
  h.clear();
  h.receive(4, stalchild(old_base + 1), kChannelOwnership);
  h.receive(4, stalchild(old_base + 2), kChannelOwnership);
  CHECK(h.session.stats().object_refused == refused + 2);
  CHECK(messages_to<ObjectSpawn>(h, 3).empty());
  CHECK(clashes() == 1);
  CHECK(std::any_of(lines.begin(), lines.end(), [&](const std::string& l) {
    return l.find("player 2's Enemy_Stalchild 2:" + std::to_string(old_base + 1) + " is still alive in HyruleField") !=
           std::string::npos;
  }));
  // Its own enemy said twice is no clash.
  h.now += 61'000'000;
  h.receive(4, stalchild(base + 1), kChannelOwnership);
  CHECK(clashes() == 1);
}

TEST_CASE("a made enemy goes on with a player who has its copy when its owner leaves") {
  OwnerHarness h;
  const ObjectId stalchild{ObjectKind::made, 1, 1};
  h.receive(1, ObjectSpawn{0, stalchild, "Enemy_Stalchild", 0, state_at(3, 2)}, kChannelOwnership);
  h.receive(2, present_in("Field", {placed(7), stalchild}), kChannelOwnership);
  h.clear();
  SUBCASE("the owner changes scene") {
    h.receive(1, standing("Kakariko", 0), kChannelPlayerSamples);
  }
  SUBCASE("the owner stops listing it and sends no remove: after 1 s") {
    h.receive(1, present_in("Field", {placed(7), stalchild}), kChannelOwnership);
    h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
    h.run(750'000);
    CHECK(h.session.object_owner(stalchild) == owned(1, 0));
    h.run(500'000);
  }
  CHECK(h.session.object_owner(stalchild) == owned(2, 1));
  CHECK(messages_to<ObjectRemove>(h, 2).empty());
  CHECK(messages_to<HandoverState>(h, 2).back() == HandoverState{1, stalchild, 1, state_at(3, 2)});
  CHECK(messages_to<ObjectOwner>(h, 2).back() == ObjectOwner{stalchild, 2, 1, 0});

  // A player entering now learns that its maker no longer owns it.
  h.join(3, "Saria");
  h.clear();
  h.receive(3, present_in("Field", {}), kChannelOwnership);
  CHECK(messages_to<ObjectSpawn>(h, 3) ==
        std::vector<ObjectSpawn>{{2, stalchild, "Enemy_Stalchild", object_spawn::settled, state_at(3, 2)}});
  CHECK(messages_to<ObjectOwner>(h, 3) == std::vector<ObjectOwner>{{stalchild, 2, 1, 0}});
}

TEST_CASE("the owner's remove right after it stops listing its made enemy removes it") {
  OwnerHarness h;
  const ObjectId stalchild{ObjectKind::made, 1, 1};
  h.receive(1, ObjectSpawn{0, stalchild, "Enemy_Stalchild", 0, state_at(3, 2)}, kChannelOwnership);
  h.receive(1, present_in("Field", {placed(7), stalchild}), kChannelOwnership);
  h.receive(2, present_in("Field", {placed(7), stalchild}), kChannelOwnership);
  h.clear();
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectRemove{0, stalchild, 0, RemoveReason::dead, {}}, kChannelOwnership);
  h.run(2 * kSecond);
  CHECK_FALSE(h.session.object_owner(stalchild).has_value());
  CHECK(messages_to<ObjectRemove>(h, 2).size() == 1);
  CHECK(messages_to<ObjectOwner>(h, 2).empty());
}

TEST_CASE("a late message does not take back a scene the player left, a real return does") {
  OwnerHarness h;
  h.receive(1, standing("Kakariko", 0), kChannelPlayerSamples);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.clear();
  // Its object thread still lists the Field; its samples already say Kakariko.
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(1, standing("Kakariko", 0), kChannelPlayerSamples);
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  CHECK(h.session.stats().stale_scenes == 2);
  CHECK(messages_to<ObjectOwner>(h, 1).empty());
  CHECK(messages_to<ObjectOwner>(h, 2).empty());
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  // A real walk back is taken at once, however soon: its samples say so.
  h.receive(1, standing("Field", 3), kChannelPlayerSamples);
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  CHECK(h.session.stats().stale_scenes == 2);
  CHECK(messages_to<ObjectOwner>(h, 1) == std::vector<ObjectOwner>{{placed(7), 2, 1, 0}});
  // And the other way round: the list moves on first, a late sample repeats.
  h.clear();
  h.receive(1, present_in("Kakariko", {}), kChannelOwnership);
  h.receive(1, standing("Field", 3), kChannelPlayerSamples);
  CHECK(h.session.stats().stale_scenes == 3);
  h.receive(2, ObjectSample{0, placed(7), 1, state_at(1, 12)}, kChannelObjectSamples);
  CHECK(messages_to<ObjectSample>(h, 1).empty());  // player 1 is in Kakariko
}

TEST_CASE("a late player sample (order-free) is relayed but never takes the player back to a scene it left") {
  OwnerHarness h;
  PlayerSample now = standing("Kakariko", 0);
  now.time.server_time_us = 2'000'000;
  h.receive(1, now, kChannelPlayerSamples);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.clear();
  // Sent 10 ms before the Kakariko one, still in the Field; it came after it (design-sync-smoothness-0152 P2).
  PlayerSample before = standing("Field", 3);
  before.time.server_time_us = 1'990'000;
  h.receive(1, before, kChannelPlayerSamples);
  CHECK(h.session.stats().late_samples == 1);
  CHECK(messages_to<ObjectOwner>(h, 1).empty());
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  h.receive(2, ObjectSample{0, placed(7), 1, state_at(1, 12)}, kChannelObjectSamples);
  CHECK(messages_to<ObjectSample>(h, 1).empty());  // player 1 is still in Kakariko
  // Its clock moved back a little: an older stamp, but sent later (a newer sequence): where it is now.
  PlayerSample moved = standing("Kakariko", 0);
  moved.time = {2'050'000, 7};
  h.receive(1, moved, kChannelPlayerSamples);
  moved.time = {2'020'000, 8};
  h.receive(1, moved, kChannelPlayerSamples);
  CHECK(h.session.stats().late_samples == 1);
  // A real return is taken at once.
  PlayerSample back = standing("Field", 3);
  back.time.server_time_us = 2'100'000;
  h.receive(1, back, kChannelPlayerSamples);
  CHECK(h.session.stats().late_samples == 1);
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  REQUIRE(messages_to<ObjectOwner>(h, 1).size() == 1);
  CHECK(messages_to<ObjectOwner>(h, 1)[0].owner == 2);
  CHECK(messages_to<ObjectOwner>(h, 1)[0].epoch == 1);
  CHECK(messages_to<ObjectOwner>(h, 1)[0].state);  // (sync-all S5: where it is now)
}

TEST_CASE("a late player sample in the same place still goes to the others") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {}), kChannelOwnership);
  PlayerSample newer = standing("Graveyard", 1);
  newer.time.server_time_us = 3'000'000;
  PlayerSample older = standing("Graveyard", 0);
  older.time.server_time_us = 2'980'000;
  h.receive(1, newer, kChannelPlayerSamples);
  h.receive(1, older, kChannelPlayerSamples);
  CHECK(h.session.stats().late_samples == 1);
  CHECK(messages_to<PlayerSample>(h, 2).size() == 2);  // presence there places the late one by its stamp
}

TEST_CASE("an object sample older than its object's newest (order-free, late) is neither taken nor relayed") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.clear();
  ObjectState newer = state_at(2, 10);
  newer.time.server_time_us = 5'000'000;
  ObjectState older = state_at(1, 12);  // its life before the hit: taken, it would read as a refill
  older.time.server_time_us = 4'950'000;
  h.receive(1, ObjectSample{0, placed(7), 0, newer}, kChannelObjectSamples);
  h.receive(1, ObjectSample{0, placed(7), 0, older}, kChannelObjectSamples);
  auto to2 = messages_to<ObjectSample>(h, 2);
  REQUIRE(to2.size() == 1);
  CHECK(to2[0].state.time.server_time_us == 5'000'000);
  CHECK(h.session.stats().late_samples == 1);
  CHECK(h.session.stats().object_relayed == 1);
  // The same stamp again is no late one (taken as before); a stamp further back than kLateStampUs is the owner's
  // clock set back: taken.
  h.receive(1, ObjectSample{0, placed(7), 0, newer}, kChannelObjectSamples);
  ObjectState reset = state_at(3, 10);
  reset.time.server_time_us = 1'000'000;
  h.receive(1, ObjectSample{0, placed(7), 0, reset}, kChannelObjectSamples);
  CHECK(h.session.stats().late_samples == 1);
  CHECK(h.session.stats().object_relayed == 3);
}

TEST_CASE("owners are said again every 10 s, for a game that forgot them") {
  OwnerHarness h;
  h.run(9 * kSecond);
  h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
  CHECK(messages_to<ObjectOwner>(h, 2).empty());
  h.run(kSecond);
  h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
  CHECK(messages_to<ObjectOwner>(h, 2) == std::vector<ObjectOwner>{{placed(7), 1, 0, 0}});
  CHECK(h.session.stats().owners_refreshed == 1);
  h.clear();
  h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
  CHECK(messages_to<ObjectOwner>(h, 2).empty());
}

// Issue 133 (Discord testers): A killed a Deku Tree room, B came in
// later and found the enemies still standing. The server had forgotten them
// once no game had them loaded.
TEST_CASE("a kill is told to a game that loads the enemy later, until a witness respawns it") {
  ObjectHarness h;
  h.receive(1, present_in("DekuTree", {placed(7), placed(8)}), kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(1, 0));
  h.receive(1, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {1, 2, 3}}, kChannelOwnership);
  h.receive(1, present_in("DekuTree", {placed(8)}), kChannelOwnership);
  CHECK_FALSE(h.session.object_owner(placed(7)).has_value());  // nobody has it: forgotten
  h.clear();

  // B comes in later: told it is dead, no owner, once.
  h.receive(2, present_in("DekuTree", {placed(7), placed(8)}), kChannelOwnership);
  CHECK(messages_to<ObjectRemove>(h, 2) ==
        std::vector<ObjectRemove>{{1, placed(7), 0, RemoveReason::dead, {1, 2, 3}}});
  for (const ObjectOwner& o : messages_to<ObjectOwner>(h, 2)) CHECK(o.id != placed(7));
  CHECK_FALSE(h.session.object_owner(placed(7)).has_value());
  CHECK(h.session.stats().dead_told == 1);
  h.clear();
  h.receive(2, present_in("DekuTree", {placed(7), placed(8)}), kChannelOwnership);
  CHECK(messages_to<ObjectRemove>(h, 2).empty());
  // Its copy deleted, B lists it no more; a third player coming in is told too.
  h.receive(2, present_in("DekuTree", {placed(8)}), kChannelOwnership);
  h.clear();
  h.receive(3, present_in("DekuTree", {placed(7)}), kChannelOwnership);
  CHECK(messages_to<ObjectRemove>(h, 3).size() == 1);
  h.receive(3, present_in("DekuTree", {}), kChannelOwnership);

  // A's game loads the room again and lists it: respawned, alive for all.
  h.clear();
  h.receive(1, present_in("DekuTree", {placed(7), placed(8)}), kChannelOwnership);
  CHECK(messages_to<ObjectRemove>(h, 1).empty());
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  CHECK(h.session.stats().dead_respawned == 1);
  h.receive(2, present_in("DekuTree", {placed(7), placed(8)}), kChannelOwnership);
  CHECK(messages_to<ObjectRemove>(h, 2).empty());
}

TEST_CASE("fix-enemy-no-owner: a respawn while a slower game still lists the dying copy is owned anew") {
  ObjectHarness h;
  h.receive(1, present_in("DekuTree", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("DekuTree", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {}}, kChannelOwnership);
  h.receive(1, present_in("DekuTree", {}), kChannelOwnership);  // A's game dropped it from its walk
  h.receive(2, present_in("DekuTree", {placed(7)}), kChannelOwnership);  // B's dying copy, still listed
  CHECK(h.session.object_owner(placed(7)) == owned(0, 0));  // kept, removed, owned by nobody
  h.clear();
  // A's room loads again: respawned. The kept removed one is reset, A owns the new one.
  h.receive(1, present_in("DekuTree", {placed(7)}), kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  CHECK(h.session.stats().dead_respawned == 1);
  CHECK(h.session.stats().dead_reset == 1);
  // B's copy leaves its list, then B's game loads the new one: told the owner; its hits reach A.
  h.receive(2, present_in("DekuTree", {}), kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  h.clear();
  h.receive(2, present_in("DekuTree", {placed(7)}), kChannelOwnership);
  CHECK(messages_to<ObjectOwner>(h, 2).size() == 1);
  CHECK(messages_to<ObjectRemove>(h, 2).empty());
  h.receive(2, Damage{0, placed(7), 0, 2, 0, {}, {}}, kChannelOwnership);
  CHECK(messages_to<Damage>(h, 1).size() == 1);
}

TEST_CASE("a copy still dying in a witness's game is no respawn, and an empty scene forgets kills") {
  ObjectHarness h;
  h.receive(1, present_in("DekuTree", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("DekuTree", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {}}, kChannelOwnership);
  h.receive(1, present_in("DekuTree", {}), kChannelOwnership);
  h.clear();
  // B's copy is still on its list for a moment: nothing told, nothing respawned.
  h.receive(2, present_in("DekuTree", {placed(7)}), kChannelOwnership);
  CHECK(messages_to<ObjectRemove>(h, 2).empty());
  CHECK(h.session.stats().dead_respawned == 0);
  h.receive(2, present_in("DekuTree", {}), kChannelOwnership);
  // A newcomer while A and B are still in the scene is told.
  h.receive(3, present_in("DekuTree", {placed(7)}), kChannelOwnership);
  CHECK(messages_to<ObjectRemove>(h, 3).size() == 1);
  h.receive(3, present_in("Field", {}), kChannelOwnership);

  // Everyone leaves the Deku Tree: its games load the room anew next time.
  h.receive(1, present_in("Field", {}), kChannelOwnership);
  h.receive(2, present_in("Field", {}), kChannelOwnership);
  h.clear();
  h.receive(3, present_in("DekuTree", {placed(7)}), kChannelOwnership);
  CHECK(messages_to<ObjectRemove>(h, 3).empty());
  CHECK(h.session.object_owner(placed(7)) == owned(3, 0));
}

// Lane run NEXT2-70: A killed an Octorok, went to Zora River alone and came
// back while B stayed. A's game loaded the scene anew and listed the
// Octorok: it was taken as a respawn and stood alive again in A's game only.
TEST_CASE("a witness that leaves the scene and comes back while another stayed is told the kill") {
  ObjectHarness h;
  h.receive(1, present_in("Valley", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Valley", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {4, 5, 6}}, kChannelOwnership);
  h.receive(1, present_in("Valley", {}), kChannelOwnership);
  h.receive(2, present_in("Valley", {}), kChannelOwnership);
  // A (the owner that killed it) leaves alone; B stays.
  h.receive(1, present_in("River", {}), kChannelOwnership);
  h.clear();
  h.receive(1, present_in("Valley", {placed(7)}), kChannelOwnership);
  CHECK(messages_to<ObjectRemove>(h, 1) ==
        std::vector<ObjectRemove>{{1, placed(7), 0, RemoveReason::dead, {4, 5, 6}}});
  CHECK_FALSE(h.session.object_owner(placed(7)).has_value());
  CHECK(h.session.stats().dead_respawned == 0);
  // The same for B when it goes and comes back while A stays.
  h.receive(2, present_in("River", {}), kChannelOwnership);
  h.clear();
  h.receive(2, present_in("Valley", {placed(7)}), kChannelOwnership);
  CHECK(messages_to<ObjectRemove>(h, 2).size() == 1);
  CHECK(h.session.stats().dead_respawned == 0);
}

// ---- Security (net-security) ----

namespace {

// ENet's form of an IPv4 address: the four bytes in memory order.
std::uint32_t enet_address(unsigned char a, unsigned char b, unsigned char c, unsigned char d) {
  const unsigned char bytes[4] = {a, b, c, d};
  std::uint32_t out = 0;
  std::memcpy(&out, bytes, 4);
  return out;
}

}  // namespace

TEST_CASE("security: a player relaying big messages is held to the byte rate") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  // TEST_PAYLOAD is relayed as it came; 60 KB each, 100 at once, used to
  // reach every other player whole (6 MB in one go, 15 MB/s sustained).
  TestPayload big{1, std::vector<std::uint8_t>(60'000, 0)};
  const std::size_t size = bytes_of(big).size();
  for (int i = 0; i < 100; ++i) h.receive(1, big, kChannelPlayerSamples);
  // Unreliable: down to the quarter second kept for the reliable channels.
  const std::size_t reserve = (1u << 20) / 4;
  const std::size_t burst = (2 * (1u << 20) - reserve) / size;  // 30
  CHECK(h.to(2).size() == burst);
  CHECK(h.session.stats().rate_limited == 100 - burst);
  // A second later one second's worth more goes through.
  h.clear();
  h.now += 1'000'000;
  for (int i = 0; i < 100; ++i) h.receive(1, big, kChannelPlayerSamples);
  const std::size_t left = 2 * (1u << 20) - burst * size;  // what the burst did not use
  CHECK(h.to(2).size() == (left + (1u << 20) - reserve) / size);
  // The other player is not affected, and small messages flow again once
  // the budget has refilled.
  h.clear();
  h.receive(2, Chat{0, "hi"}, kChannelSession);
  CHECK(h.to(1).size() == 1);
  h.now += 100'000;
  h.clear();
  h.receive(1, Chat{0, "hi"}, kChannelSession);
  CHECK(h.to(2).size() == 1);
}

TEST_CASE("security: the protocol's own traffic stays under the byte rate") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  PlayerSample sample;
  sample.time = {1, 1};
  sample.position = Vec3{1, 2, 3};
  sample.scene = std::string(kMaxSceneChars, 'x');
  sample.animation = Animation{std::string(kMaxAnimationChars, 'a'), 1.0f, 0.0f};
  // 60 full samples and 10 reliable messages of a longest chat line's size a second for 10 seconds (TEST_PAYLOAD:
  // CHAT itself is held to kChatLines in kChatWindowUs since protocol 26, far under this).
  int sent = 0;
  for (int i = 0; i < 600; ++i) {
    h.now += 16'667;
    h.receive(1, sample, kChannelPlayerSamples);
    ++sent;
    if (i % 6 == 0) {
      h.receive(1, TestPayload{static_cast<std::uint32_t>(i), std::vector<std::uint8_t>(kMaxChatChars + 3, 'c')},
                kChannelSession);
      ++sent;
    }
  }
  CHECK(h.to(2).size() == static_cast<std::size_t>(sent));
  CHECK(h.session.stats().rate_limited == 0);
}

TEST_CASE("security: full poses with held pieces stay under the byte rate") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  // The heaviest real traffic (docs/puppet.md, "Pose"): Link's 300 bones with
  // rotation, translation and scale, 30 a second, plus two held pieces of 64
  // bones (sling-fire), and 60 samples a second, for 10 seconds.
  auto pose = [](std::uint32_t skeleton, std::uint16_t bones) {
    PlayerPose p;
    p.time = {1, 1};
    p.skeleton = skeleton;
    for (std::uint16_t b = 0; b < bones; ++b) {
      PoseBone bone;
      bone.bone = b;
      bone.rotation = std::uint32_t{4};
      bone.translation = std::array<std::int16_t, 3>{1, 2, 3};
      bone.scale = std::array<std::int16_t, 3>{1, 2, 3};
      p.bones.push_back(bone);
    }
    return p;
  };
  const PlayerPose link = pose(1, 300);
  const PlayerPose sling = pose(2, 64);
  const PlayerPose shield = pose(3, 64);
  PlayerSample sample;
  sample.time = {1, 1};
  sample.position = Vec3{1, 2, 3};
  int sent = 0;
  for (int i = 0; i < 600; ++i) {
    h.now += 16'667;
    h.receive(1, sample, kChannelPlayerSamples);
    ++sent;
    if (i % 2 == 0) {
      h.receive(1, link, kChannelPlayerSamples);
      h.receive(1, sling, kChannelPlayerSamples);
      h.receive(1, shield, kChannelPlayerSamples);
      sent += 3;
    }
  }
  CHECK(h.to(2).size() == static_cast<std::size_t>(sent));
  CHECK(h.session.stats().rate_limited == 0);
}

TEST_CASE("security: an unreliable flood leaves bytes for the reliable channels") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  TestPayload big{1, std::vector<std::uint8_t>(60'000, 0)};
  for (int i = 0; i < 100; ++i) h.receive(1, big, kChannelPlayerSamples);
  CHECK(h.session.stats().rate_limited > 0);
  h.clear();
  // Same moment, no refill: the player's chat still goes.
  h.receive(1, Chat{0, std::string(kMaxChatChars, 'c')}, kChannelSession);
  CHECK(h.to(2).size() == 1);
}

TEST_CASE("security: --allow lets only the listed addresses connect") {
  SessionConfig config;
  config.allowed = {*parse_address_range("25.0.0.0/8"), *parse_address_range("192.168.1.20")};
  Session s(config);
  CHECK(s.connected(1, 0, enet_address(25, 1, 2, 3)));
  CHECK(s.connected(2, 0, enet_address(192, 168, 1, 20)));
  CHECK(!s.connected(3, 0, enet_address(192, 168, 1, 21)));
  CHECK(!s.connected(4, 0, enet_address(26, 1, 2, 3)));
  CHECK(!s.connected(5, 0, std::nullopt));  // no address: not allowed either
  CHECK(s.stats().not_allowed == 3);
  CHECK(s.stats().dropped() == 0);  // connections, not packets
  // Without --allow, anyone.
  Session open{SessionConfig{}};
  CHECK(open.connected(1, 0, enet_address(8, 8, 8, 8)));
  CHECK(open.stats().not_allowed == 0);
}

TEST_CASE("security: address ranges parse strictly") {
  const auto one = parse_address_range("25.1.2.3");
  REQUIRE(one.has_value());
  CHECK(one->first == 0x19010203u);
  CHECK(one->prefix == 32);
  CHECK(one->contains(0x19010203u));
  CHECK(!one->contains(0x19010204u));
  const auto net = parse_address_range("100.64.0.0/10");
  REQUIRE(net.has_value());
  CHECK(net->contains(ipv4_of(enet_address(100, 100, 1, 1))));
  CHECK(!net->contains(ipv4_of(enet_address(100, 128, 0, 1))));
  CHECK(parse_address_range("0.0.0.0/0")->contains(0xFFFFFFFFu));
  for (const char* bad : {"", "25", "25.1.2", "25.1.2.3.4", "256.1.1.1", "25.1.2.3/33", "25.1.2.3/",
                          "25.1.2.3/8x", "a.b.c.d", "25.1.2.3 ", " 25.1.2.3", "::1", "localhost",
                          "1234.1.1.1", "25..2.3"}) {
    CAPTURE(bad);
    CHECK(!parse_address_range(bad).has_value());
  }
  CHECK(ipv4_of(enet_address(1, 2, 3, 4)) == 0x01020304u);
}

TEST_CASE("security: names with invisible or bidi characters are refused") {
  Harness h;
  h.join(1, "Link");
  h.clear();
  const char* cases[] = {
      "Li" "\xE2\x80\x8B" "nk",       // zero-width space: looks like Link
      "" "\xE2\x80\xAE" "kniL",       // right-to-left override
      "Link" "\xE2\x81\xA0" "",       // word joiner
      "" "\xEF\xBB\xBF" "Link",       // byte order mark
      "Li" "\xC2\xAD" "nk",       // soft hyphen
      "Link\U000E0041",   // tag character
  };
  ConnectionId id = 10;
  for (const char* name : cases) {
    CAPTURE(name);
    ++id;
    h.connect(id);
    h.receive(id, hello_from(name), kChannelSession);
    const auto refused = only_message_to<Refused>(h, id);
    REQUIRE(refused.has_value());
    CHECK(refused->reason == RefuseReason::bad_name);
    h.clear();
  }
  // Ordinary letters from other scripts are fine.
  h.join(30, "Zelda" "\xC3\xA9" "");
  h.join(31, "" "\xE3\x83\xAA" "" "\xE3\x83\xB3" "" "\xE3\x82\xAF" "");
  // An emoji with its presentation selector (U+2764 U+FE0F, a red heart).
  h.join(32, "Link " "\xE2\x9D\xA4" "\xEF\xB8\x8F");
  CHECK(h.session.player_count() == 4);
}

// --- The join password (protocol 9, docs/protocol.md "Join password") ---

namespace {

SessionConfig with_password(const std::string& password) {
  SessionConfig config;
  config.join_password = password;
  return config;
}

// Sends HELLO and returns the JOIN_CHALLENGE's nonce.
JoinNonce challenge_for(Harness& h, ConnectionId id, const std::string& nickname) {
  h.connect(id);
  h.clear();
  h.receive(id, hello_from(nickname), kChannelSession);
  auto challenge = only_message_to<JoinChallenge>(h, id);
  REQUIRE(challenge);
  CHECK(h.dropped.empty());
  return challenge->nonce;
}

}  // namespace

TEST_CASE("join password: the right proof is welcomed") {
  Harness h(with_password("hunter2"));
  const JoinNonce nonce = challenge_for(h, 1, "Link");
  CHECK(h.session.player_count() == 0);  // not in before the proof
  h.clear();
  h.receive(1, JoinProof{h.proof("hunter2", nonce)}, kChannelSession);
  bool welcomed = false;
  for (const Sent& s : h.to(1)) welcomed = welcomed || std::holds_alternative<Welcome>(s.message);
  CHECK(welcomed);
  CHECK(h.dropped.empty());
  CHECK(h.session.player_count() == 1);
  CHECK(h.session.stats().bad_password == 0);
}

TEST_CASE("join password: a wrong proof is refused with bad_password and closed") {
  Harness h(with_password("hunter2"));
  const JoinNonce nonce = challenge_for(h, 1, "Link");
  h.clear();
  h.receive(1, JoinProof{h.proof("hunter3", nonce)}, kChannelSession);
  auto refused = only_message_to<Refused>(h, 1);
  REQUIRE(refused);
  CHECK(refused->reason == RefuseReason::bad_password);
  CHECK(h.dropped == std::vector<ConnectionId>{1});
  CHECK(h.session.player_count() == 0);
  CHECK(h.session.stats().bad_password == 1);
  // A second try on the same connection goes nowhere: it is closing.
  h.clear();
  h.receive(1, JoinProof{h.proof("hunter2", nonce)}, kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.player_count() == 0);
}

TEST_CASE("join password: a game with no password (the empty one's proof) is refused") {
  Harness h(with_password("hunter2"));
  const JoinNonce nonce = challenge_for(h, 1, "Link");
  h.clear();
  h.receive(1, JoinProof{h.proof("", nonce)}, kChannelSession);
  auto refused = only_message_to<Refused>(h, 1);
  REQUIRE(refused);
  CHECK(refused->reason == RefuseReason::bad_password);
}

TEST_CASE("join password: the same network joins with the same-network key when the host lets it, and only it") {
  SessionConfig config = with_password("hunter2");
  config.same_network_open = true;
  Harness h(config);
  // From a private address: in, with the traffic sealed as for any player.
  h.connect(1, enet_address(192, 168, 1, 20));
  h.clear();
  h.receive(1, hello_from("Link"), kChannelSession);
  auto challenge = only_message_to<JoinChallenge>(h, 1);
  REQUIRE(challenge);
  h.clear();
  h.receive(1, JoinProof{h.proof(std::string(kSameNetworkPassword), challenge->nonce)}, kChannelSession);
  bool welcomed = false;
  for (const Sent& s : h.to(1)) welcomed = welcomed || std::holds_alternative<Welcome>(s.message);
  CHECK(welcomed);
  CHECK(h.session.player_count() == 1);
  CHECK(h.session.stats().same_network_joins == 1);
  CHECK(h.session.stats().bad_password == 0);
  // The join password still works from there, and counts as the password.
  h.connect(2, enet_address(10, 0, 0, 7));
  h.clear();
  h.receive(2, hello_from("Saria"), kChannelSession);
  challenge = only_message_to<JoinChallenge>(h, 2);
  REQUIRE(challenge);
  h.receive(2, JoinProof{h.proof("hunter2", challenge->nonce)}, kChannelSession);
  CHECK(h.session.player_count() == 2);
  CHECK(h.session.stats().same_network_joins == 1);
  // From an internet address, from 127.0.0.1 (a relay's or a join helper's way in) or from no known address: refused.
  ConnectionId id = 3;
  for (std::optional<std::uint32_t> from : {std::optional<std::uint32_t>(enet_address(8, 8, 4, 4)),
                                            std::optional<std::uint32_t>(enet_address(127, 0, 0, 1)),
                                            std::optional<std::uint32_t>(enet_address(100, 64, 0, 9)),
                                            std::optional<std::uint32_t>()}) {
    h.connect(id, from);
    h.clear();
    h.receive(id, hello_from("Mido"), kChannelSession);
    challenge = only_message_to<JoinChallenge>(h, id);
    REQUIRE(challenge);
    h.clear();
    h.receive(id, JoinProof{h.proof(std::string(kSameNetworkPassword), challenge->nonce)}, kChannelSession);
    auto refused = only_message_to<Refused>(h, id);
    REQUIRE(refused);
    CHECK(refused->reason == RefuseReason::bad_password);
    ++id;
  }
  CHECK(h.session.player_count() == 2);
  CHECK(h.session.stats().same_network_joins == 1);
}

TEST_CASE("join password: a same-network join keeps no old password when the host changes it") {
  SessionConfig config = with_password("hunter2");
  config.same_network_open = true;
  Harness h(config);
  auto join = [&](ConnectionId id, std::uint32_t address, std::optional<RejoinTokenBytes> token) {
    h.clear();
    h.connect(id, address);
    if (token) h.receive(id, RejoinClaim{*token}, kChannelSession);
    h.receive(id, hello_from("Link"), kChannelSession);
    const auto challenge = only_message_to<JoinChallenge>(h, id);
    REQUIRE(challenge.has_value());
    h.clear();
    h.receive(id, JoinProof{h.proof(std::string(kSameNetworkPassword), challenge->nonce)}, kChannelSession);
    return h.to(id);
  };
  join(1, enet_address(192, 168, 1, 20), std::nullopt);
  REQUIRE(h.session.player_count() == 1);
  h.session.set_join_password("deku-tree");
  CHECK(h.session.old_password_count() == 0);   // (the key is no password of theirs to keep)
  // Its token and the key from the internet: refused, as any wrong password.
  h.now += 1'000'000;
  CHECK(refused_reason(join(2, enet_address(8, 8, 4, 4), token_of(h, 1))) == RefuseReason::bad_password);
}

TEST_CASE("join password: a host that keeps the password for its own network refuses the same-network key there") {
  Harness h(with_password("hunter2"));   // (same_network_open off: as before)
  h.connect(1, enet_address(192, 168, 1, 20));
  h.clear();
  h.receive(1, hello_from("Link"), kChannelSession);
  auto challenge = only_message_to<JoinChallenge>(h, 1);
  REQUIRE(challenge);
  h.clear();
  h.receive(1, JoinProof{h.proof(std::string(kSameNetworkPassword), challenge->nonce)}, kChannelSession);
  auto refused = only_message_to<Refused>(h, 1);
  REQUIRE(refused);
  CHECK(refused->reason == RefuseReason::bad_password);
  CHECK(h.session.stats().same_network_joins == 0);
}

TEST_CASE("join password: which addresses are the same network") {
  CHECK(is_same_network(ipv4_of(enet_address(10, 1, 2, 3))));
  CHECK(is_same_network(ipv4_of(enet_address(172, 16, 0, 1))));
  CHECK(is_same_network(ipv4_of(enet_address(172, 31, 255, 254))));
  CHECK(is_same_network(ipv4_of(enet_address(192, 168, 0, 10))));
  CHECK(is_same_network(ipv4_of(enet_address(169, 254, 9, 9))));
  CHECK(!is_same_network(ipv4_of(enet_address(127, 0, 0, 1))));     // (a relay's and a helper's)
  CHECK(!is_same_network(ipv4_of(enet_address(172, 32, 0, 1))));
  CHECK(!is_same_network(ipv4_of(enet_address(100, 64, 0, 1))));    // (a carrier's NAT, a VPN's: not this network)
  CHECK(!is_same_network(ipv4_of(enet_address(25, 1, 2, 3))));
  CHECK(!is_same_network(ipv4_of(enet_address(8, 8, 8, 8))));
  // The ranges' edges (row 251: LAN joins need no password, the internet's still do).
  CHECK(is_same_network(ipv4_of(enet_address(10, 0, 0, 0))));
  CHECK(is_same_network(ipv4_of(enet_address(10, 255, 255, 255))));
  CHECK(!is_same_network(ipv4_of(enet_address(9, 255, 255, 255))));
  CHECK(!is_same_network(ipv4_of(enet_address(11, 0, 0, 0))));
  CHECK(!is_same_network(ipv4_of(enet_address(172, 15, 255, 255))));
  CHECK(is_same_network(ipv4_of(enet_address(172, 16, 0, 0))));
  CHECK(is_same_network(ipv4_of(enet_address(192, 168, 255, 255))));
  CHECK(!is_same_network(ipv4_of(enet_address(192, 167, 255, 255))));
  CHECK(!is_same_network(ipv4_of(enet_address(192, 169, 0, 0))));
  CHECK(is_same_network(ipv4_of(enet_address(169, 254, 0, 0))));
  CHECK(!is_same_network(ipv4_of(enet_address(169, 253, 255, 255))));
  CHECK(!is_same_network(ipv4_of(enet_address(169, 255, 0, 0))));
  CHECK(!is_same_network(ipv4_of(enet_address(0, 0, 0, 0))));
  CHECK(!is_same_network(ipv4_of(enet_address(255, 255, 255, 255))));
  CHECK(!is_same_network(ipv4_of(enet_address(127, 255, 255, 255))));
}

TEST_CASE("join password: which IPv6 addresses are the same network, IPv4-mapped ones by their IPv4") {
  using V6 = std::array<std::uint8_t, 16>;
  const auto mapped = [](std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d) {
    return V6{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, a, b, c, d};
  };
  CHECK(is_same_network_ipv6(V6{0xFC, 0x00, 1}));                     // fc00::/7, both halves
  CHECK(is_same_network_ipv6(V6{0xFD, 0x12, 0x34}));
  CHECK(!is_same_network_ipv6(V6{0xFB, 0xFF}));
  CHECK(!is_same_network_ipv6(V6{0xFE, 0x00}));
  CHECK(is_same_network_ipv6(V6{0xFE, 0x80}));                        // fe80::/10
  CHECK(is_same_network_ipv6(V6{0xFE, 0xBF, 0xFF}));
  CHECK(!is_same_network_ipv6(V6{0xFE, 0xC0}));                       // (fec0::, the old site-local: not taken)
  CHECK(!is_same_network_ipv6(V6{0xFE, 0x7F}));
  CHECK(!is_same_network_ipv6(V6{0x20, 0x01, 0x0d, 0xb8}));           // a global one
  CHECK(!is_same_network_ipv6(V6{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}));   // ::1 (as 127/8)
  CHECK(!is_same_network_ipv6(V6{}));                                 // ::
  CHECK(is_same_network_ipv6(mapped(192, 168, 1, 20)));
  CHECK(is_same_network_ipv6(mapped(10, 0, 0, 1)));
  CHECK(is_same_network_ipv6(mapped(172, 31, 0, 1)));
  CHECK(is_same_network_ipv6(mapped(169, 254, 1, 1)));
  CHECK(!is_same_network_ipv6(mapped(127, 0, 0, 1)));                 // (a relay's and a helper's)
  CHECK(!is_same_network_ipv6(mapped(8, 8, 8, 8)));
  CHECK(!is_same_network_ipv6(mapped(100, 64, 0, 1)));
  // IPv4-compatible (::a.b.c.d) and NAT64 (64:ff9b::a.b.c.d) are not mapped ones: a private IPv4 there is not
  // this network.
  CHECK(!is_same_network_ipv6(V6{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 192, 168, 1, 20}));
  CHECK(!is_same_network_ipv6(V6{0, 0x64, 0xFF, 0x9B, 0, 0, 0, 0, 0, 0, 0, 0, 192, 168, 1, 20}));
  CHECK(!is_same_network_ipv6(V6{0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0xFF, 0xFF, 192, 168, 1, 20}));
}

TEST_CASE("join password: no proof at all times out like a missing HELLO") {
  SessionConfig config = with_password("hunter2");
  config.hello_timeout_us = 1'000'000;
  Harness h(config);
  challenge_for(h, 1, "Link");
  h.receive(1, Chat{0, "let me in"}, kChannelSession);  // anything but a proof
  CHECK(h.session.stats().before_welcome == 1);
  h.now += 1'000'000;
  h.session.tick(h.now);
  h.collect();
  CHECK(std::find(h.dropped.begin(), h.dropped.end(), ConnectionId{1}) != h.dropped.end());
  CHECK(h.session.player_count() == 0);
}

TEST_CASE("join password: a recorded proof does not work on another connection") {
  Harness h(with_password("hunter2"));
  const JoinNonce first = challenge_for(h, 1, "Link");
  const JoinProofBytes recorded = h.proof("hunter2", first);
  h.receive(1, JoinProof{recorded}, kChannelSession);
  REQUIRE(h.session.player_count() == 1);

  // Someone who saw that proof on the wire sends it again on a connection of
  // their own: their nonce is a new one, so it does not match.
  const JoinNonce second = challenge_for(h, 2, "Ganon");
  CHECK(second != first);
  h.clear();
  h.receive(2, JoinProof{recorded}, kChannelSession);
  auto refused = only_message_to<Refused>(h, 2);
  REQUIRE(refused);
  CHECK(refused->reason == RefuseReason::bad_password);
  CHECK(h.session.player_count() == 1);
}

TEST_CASE("join password: one HELLO, one nonce: a second HELLO gets no new challenge") {
  Harness h(with_password("hunter2"));
  const JoinNonce nonce = challenge_for(h, 1, "Link");
  h.clear();
  h.receive(1, hello_from("Link"), kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().repeated_hello == 1);
  h.receive(1, JoinProof{h.proof("hunter2", nonce)}, kChannelSession);
  CHECK(h.session.player_count() == 1);
}

TEST_CASE("join password: a joined player's JOIN_PROOF is dropped, never relayed") {
  Harness h;  // the harness's own password, answered by it
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(1, JoinProof{}, kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().stray_proof == 1);
}

TEST_CASE("join password: a wrong protocol version is refused before any challenge") {
  Harness h(with_password("hunter2"));
  h.connect(1);
  Hello old = hello_from("Link");
  old.protocol_version = kProtocolVersion - 1;
  h.receive(1, old, kChannelSession);
  auto refused = only_message_to<Refused>(h, 1);
  REQUIRE(refused);
  CHECK(refused->reason == RefuseReason::wrong_protocol_version);
}

TEST_CASE("a 0.13.x game (protocol 20) is refused at HELLO: it cannot read OBJECT_GROUP own_owner") {
  // A protocol 20 reader drops every OBJECT_GROUP holding object_group::own_owner (check_group), so a 0.14.0 server
  // and a 0.13.x game must never share a session.
  Harness h;
  h.connect(1);
  Hello old = hello_from("Link");
  old.protocol_version = 20;
  h.receive(1, old, kChannelSession);
  auto refused = only_message_to<Refused>(h, 1);
  REQUIRE(refused);
  CHECK(refused->reason == RefuseReason::wrong_protocol_version);
  CHECK(h.session.player_count() == 0);
}

TEST_CASE("a 0.14.0 game (protocol 21) is refused at HELLO: its server drops object component 32 part_orders") {
  // A protocol 21 server keeps and relays the decoded ObjectState, which has no part_orders, so a root's orders per
  // part would never reach the other games: a 0.14.1 server and a 0.14.0 game must never share a session.
  Harness h;
  h.connect(1);
  Hello old = hello_from("Link");
  old.protocol_version = 21;
  h.receive(1, old, kChannelSession);
  auto refused = only_message_to<Refused>(h, 1);
  REQUIRE(refused);
  CHECK(refused->reason == RefuseReason::wrong_protocol_version);
  CHECK(h.session.player_count() == 0);
}

TEST_CASE("join password: the checks after it still run (a name taken is refused)") {
  Harness h(with_password("hunter2"));
  JoinNonce nonce = challenge_for(h, 1, "Link");
  h.receive(1, JoinProof{h.proof("hunter2", nonce)}, kChannelSession);
  REQUIRE(h.session.player_count() == 1);
  nonce = challenge_for(h, 2, "Link");
  h.clear();
  h.receive(2, JoinProof{h.proof("hunter2", nonce)}, kChannelSession);
  auto refused = only_message_to<Refused>(h, 2);
  REQUIRE(refused);
  CHECK(refused->reason == RefuseReason::name_taken);
}

TEST_CASE("join password: 5 wrong guesses from one address close it at connect for 60 s") {
  Harness h(with_password("hunter2"));
  const std::uint32_t guesser = 0x0A000001;
  const std::uint32_t friend_address = 0x0A000002;
  ConnectionId next = 1;
  for (int i = 0; i < 5; ++i) {
    const ConnectionId id = next++;
    h.connect(id, guesser);
    h.clear();
    h.receive(id, hello_from("Ganon"), kChannelSession);
    auto challenge = only_message_to<JoinChallenge>(h, id);
    REQUIRE(challenge);
    h.receive(id, JoinProof{h.proof("guess" + std::to_string(i), challenge->nonce)},
              kChannelSession);
  }
  CHECK(h.session.stats().bad_password == 5);
  CHECK(h.session.wrong_guess_addresses() == 1);

  // The 6th is closed at connect, before it can send anything, right password or not.
  CHECK_FALSE(h.session.connected(next++, h.now, guesser));
  CHECK(h.session.stats().password_blocked == 1);
  // Another address is not touched.
  JoinNonce nonce{};
  {
    const ConnectionId id = next++;
    h.connect(id, friend_address);
    h.clear();
    h.receive(id, hello_from("Zelda"), kChannelSession);
    auto challenge = only_message_to<JoinChallenge>(h, id);
    REQUIRE(challenge);
    h.receive(id, JoinProof{h.proof("hunter2", challenge->nonce)}, kChannelSession);
    CHECK(h.session.player_count() == 1);
  }

  // Still blocked just before the minute is over.
  h.now += 59'000'000;
  h.session.tick(h.now);
  h.collect();
  CHECK_FALSE(h.session.connected(next++, h.now, guesser));
  CHECK(h.session.stats().password_blocked == 2);

  // After 60 s the address may try again, and the right password gets in.
  h.now += 1'000'000;
  h.session.tick(h.now);
  h.collect();
  CHECK(h.session.wrong_guess_addresses() == 0);  // swept: the map does not keep it
  const ConnectionId id = next++;
  h.connect(id, guesser);
  h.clear();
  h.receive(id, hello_from("Link"), kChannelSession);
  auto challenge = only_message_to<JoinChallenge>(h, id);
  REQUIRE(challenge);
  nonce = challenge->nonce;
  h.clear();
  h.receive(id, JoinProof{h.proof("hunter2", nonce)}, kChannelSession);
  bool welcomed = false;
  for (const Sent& s : h.to(id)) welcomed = welcomed || std::holds_alternative<Welcome>(s.message);
  CHECK(welcomed);  // (Zelda timed out meanwhile: the fake clock jumped a minute)
}

TEST_CASE("join password: 4 wrong guesses, then a minute without, start the count again") {
  Harness h(with_password("hunter2"));
  const std::uint32_t address = 0x0A000003;
  ConnectionId next = 1;
  auto guess_wrong = [&] {
    const ConnectionId id = next++;
    h.connect(id, address);
    h.clear();
    h.receive(id, hello_from("Ganon"), kChannelSession);
    auto challenge = only_message_to<JoinChallenge>(h, id);
    REQUIRE(challenge);
    h.receive(id, JoinProof{h.proof("nope", challenge->nonce)}, kChannelSession);
  };
  for (int i = 0; i < 4; ++i) guess_wrong();
  h.now += 60'000'000;
  h.session.tick(h.now);
  h.collect();
  for (int i = 0; i < 4; ++i) guess_wrong();
  CHECK(h.session.connected(next++, h.now, address));
  CHECK(h.session.stats().password_blocked == 0);
}

namespace {
SavePart offered_part(std::uint8_t to, std::uint32_t transfer, std::uint16_t index, std::uint32_t crc = 0x77) {
  SavePart p;   // of a save of 3 parts
  p.to_player = to;
  p.transfer_id = transfer;
  p.reason = SaveReason::offered;
  p.total_size = 2 * kMaxSavePart + 5;
  p.crc32 = crc;
  p.index = index;
  p.count = 3;
  p.data.assign(save_part_size(p.total_size, index), 9);
  return p;
}
SaveOffer offer_of(std::uint32_t id, std::uint32_t crc = 0x77) {
  return SaveOffer{0, id, 0xabcdefu, 60, static_cast<std::uint32_t>(2 * kMaxSavePart + 5), crc, 1, false};
}
}  // namespace

TEST_CASE("a guest's newer save: offered to the host only, its parts pass once the host took it, and only those") {
  Harness h;
  h.join(1, "Link");  // the first player hosts
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  const auto& stats = h.session.stats();

  h.receive(1, offer_of(1), kChannelSession);  // the host offers itself nothing
  CHECK(h.sent.empty());
  CHECK(stats.save_refused == 1);
  h.receive(2, offer_of(5), kChannelSession);
  const auto got = only_message_to<SaveOffer>(h, 1);
  REQUIRE(got.has_value());
  CHECK(got->player_number == 2);
  CHECK(got->offer_id == 5);
  CHECK(h.to(3).empty());
  h.clear();
  h.receive(2, offer_of(5), kChannelSession);      // the same number again
  h.receive(2, offer_of(6, 0x88), kChannelSession);
  h.receive(2, offer_of(7, 0x99), kChannelSession);  // a third one
  CHECK(messages_to<SaveOffer>(h, 1).size() == 1);
  CHECK(stats.save_offers == 2);
  CHECK(stats.save_refused == 3);
  h.clear();

  h.receive(2, offered_part(1, 1, 0), kChannelSession);  // not taken
  CHECK(h.sent.empty());
  h.receive(3, SaveOfferAnswer{2, 5, SaveAnswer::take}, kChannelSession);  // not the host's answer
  h.receive(1, SaveOfferAnswer{3, 5, SaveAnswer::take}, kChannelSession);  // not who offered it
  h.receive(1, SaveOfferAnswer{2, 9, SaveAnswer::take}, kChannelSession);  // no such offer
  CHECK(h.sent.empty());
  h.receive(1, SaveOfferAnswer{2, 5, SaveAnswer::take}, kChannelSession);
  const auto answer = only_message_to<SaveOfferAnswer>(h, 2);
  REQUIRE(answer.has_value());
  CHECK(answer->answer == SaveAnswer::take);
  CHECK(h.to(3).empty());
  h.clear();

  SUBCASE("each part once, in order, to the host") {
    const auto refused = stats.save_refused;
    h.receive(3, offered_part(1, 1, 0), kChannelSession);        // another guest
    h.receive(2, offered_part(3, 1, 0), kChannelSession);        // to another guest
    h.receive(2, offered_part(1, 1, 0, 0x88), kChannelSession);  // the other save
    h.receive(2, offered_part(1, 1, 1), kChannelSession);        // not the next part
    CHECK(h.sent.empty());
    for (std::uint16_t i = 0; i < 3; ++i) h.receive(2, offered_part(1, 1, i), kChannelSession);
    const auto parts = messages_to<SavePart>(h, 1);
    REQUIRE(parts.size() == 3);
    CHECK(parts[2].player_number == 2);
    CHECK(parts[2].index == 2);
    CHECK(h.to(3).empty());
    h.clear();
    h.receive(2, offered_part(1, 2, 0), kChannelSession);  // whole: over
    CHECK(h.sent.empty());
    CHECK(stats.save_offer_parts == 3);
    CHECK(stats.save_refused == refused + 5);
    // It did not arrive whole: once more, and that was the last time.
    h.receive(1, SaveOfferAnswer{2, 5, SaveAnswer::take}, kChannelSession);
    h.receive(2, offered_part(1, 2, 0), kChannelSession);
    CHECK(messages_to<SavePart>(h, 1).size() == 1);
    h.clear();
    h.receive(1, SaveOfferAnswer{2, 5, SaveAnswer::take}, kChannelSession);
    CHECK(h.sent.empty());
  }
  SUBCASE("60 s after the take nothing passes") {
    h.receive(2, offered_part(1, 1, 0), kChannelSession);
    CHECK(messages_to<SavePart>(h, 1).size() == 1);
    h.clear();
    h.now += 60'000'000;
    h.receive(2, offered_part(1, 1, 1), kChannelSession);
    CHECK(messages_to<SavePart>(h, 1).empty());
  }
  SUBCASE("Keep closes it, and a host never sends an offered part") {
    h.receive(1, SaveOfferAnswer{2, 5, SaveAnswer::keep}, kChannelSession);
    CHECK(messages_to<SaveOfferAnswer>(h, 2).size() == 1);
    h.clear();
    h.receive(2, offered_part(1, 1, 0), kChannelSession);
    h.receive(1, offered_part(2, 1, 0), kChannelSession);
    CHECK(h.sent.empty());
  }
  SUBCASE("the host leaves: what was offered to it is over") {
    h.session.disconnected(1, h.now);
    h.collect();
    h.clear();
    h.receive(3, offered_part(2, 1, 0), kChannelSession);
    h.receive(2, offered_part(2, 1, 0), kChannelSession);
    CHECK(h.sent.empty());
  }
}

TEST_CASE("the host's save: SAVE_ASK goes to the host, SAVE_PART from the host to the asker or everyone") {
  Harness h;
  h.join(1, "Link");  // the first player hosts
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();

  h.receive(2, SaveAsk{0}, kChannelSession);
  auto ask = only_message_to<SaveAsk>(h, 1);
  REQUIRE(ask.has_value());
  CHECK(ask->player_number == 2);
  CHECK(h.to(3).empty());
  CHECK(h.session.stats().save_asks == 1);
  h.clear();

  h.receive(1, SaveAsk{0}, kChannelSession);  // the host asks itself: refused
  CHECK(h.sent.empty());
  CHECK(h.session.stats().save_refused == 1);

  SavePart part;
  part.to_player = 2;
  part.transfer_id = 7;
  part.reason = SaveReason::join;
  part.total_size = 3;
  part.crc32 = 0x1234;
  part.data = {1, 2, 3};
  h.receive(1, part, kChannelSession);
  auto got = only_message_to<SavePart>(h, 2);
  REQUIRE(got.has_value());
  CHECK(got->player_number == 1);
  CHECK(got->data == part.data);
  CHECK(h.to(3).empty());
  h.clear();

  part.to_player = 0;
  part.reason = SaveReason::host_load;
  h.receive(1, part, kChannelSession);  // the host loaded a save: every guest
  CHECK(only_message_to<SavePart>(h, 2).has_value());
  CHECK(only_message_to<SavePart>(h, 3).has_value());
  CHECK(h.to(1).empty());
  CHECK(h.session.stats().save_parts == 2);
  h.clear();

  h.receive(2, part, kChannelSession);  // a guest cannot send a save
  CHECK(h.sent.empty());
  part.to_player = 4;  // nobody
  part.reason = SaveReason::join;
  h.receive(1, part, kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().save_refused == 3);
  h.clear();

  // The host's parts are outside its message budget (60 a second, burst 120):
  // a part dropped would leave the guest's transfer unfinished.
  part.to_player = 2;
  for (int i = 0; i < 200; ++i) h.receive(1, part, kChannelSession);
  CHECK(messages_to<SavePart>(h, 2).size() == 200);
  CHECK(h.session.stats().rate_limited == 0);
}

TEST_CASE("pvp: off by default, nothing told at join, hits dropped") {
  Harness h;
  CHECK_FALSE(h.session.pvp());
  h.join(1, "Link");
  h.join(2, "Zelda");
  CHECK(messages_of<PvpMode>(h, 1).empty());
  CHECK(messages_of<PvpMode>(h, 2).empty());
  h.clear();
  h.receive(1, PvpHit{0, 2, 1, 4, {1, 2, 3}, {0, 2, 3}}, kChannelOwnership);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().pvp_hits_dropped == 1);
}

TEST_CASE("pvp: --pvp on is told at join, and hits go to their victim only") {
  SessionConfig config;
  config.pvp = true;
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  CHECK(messages_of<PvpMode>(h, 2) == std::vector<PvpMode>{PvpMode{0, true}});
  h.clear();
  h.receive(1, PvpHit{0, 3, 1, 4, {1, 2, 3}, {0, 2, 3}}, kChannelOwnership);
  CHECK(h.to(2).empty());
  const auto hit = only_message_to<PvpHit>(h, 3);
  REQUIRE(hit);
  CHECK(hit->player_number == 1);
  CHECK(hit->amount == 4);
  CHECK(h.session.stats().pvp_hits_relayed == 1);
  // To a player who is not there: dropped.
  h.clear();
  h.receive(1, PvpHit{0, 4, 1, 4, {}, {}}, kChannelOwnership);
  CHECK(h.sent.empty());
  // The victim's answer goes to everyone else, with its sender written in.
  h.receive(3, PvpHurt{0, 1, 4, 8, 0}, kChannelOwnership);
  CHECK(only_message_to<PvpHurt>(h, 1) == PvpHurt{3, 1, 4, 8, 0});
  CHECK(only_message_to<PvpHurt>(h, 2) == PvpHurt{3, 1, 4, 8, 0});
  // A hurt by itself is nobody's.
  h.clear();
  h.receive(3, PvpHurt{0, 3, 4, 8, 0}, kChannelOwnership);
  CHECK(h.sent.empty());
}

TEST_CASE("difficulty: automatic by the number of players until the host chooses") {
  Harness h;
  h.join(1, "Link");
  // Alone: the game as it is, and the joiner is told so.
  CHECK(h.difficulty_to(1) == std::vector<Difficulty>{Difficulty{}});
  CHECK(h.session.difficulty() == Difficulty{});
  h.clear();
  h.join(2, "Zelda");
  const Difficulty two{0, true, DifficultyPreset::normal, auto_difficulty(2)};
  CHECK(two.values == DifficultyValues{150, 105, 125, 160, 105});
  CHECK(h.difficulty_to(1) == std::vector<Difficulty>{two});  // one more player
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{two});  // once, not twice
  h.clear();
  h.join(3, "Saria");
  const Difficulty three{0, true, DifficultyPreset::normal, auto_difficulty(3)};
  for (ConnectionId id : {1u, 2u, 3u}) {
    CHECK(h.difficulty_to(id) == std::vector<Difficulty>{three});
  }
  // A player leaves: back down, for those who stay.
  h.clear();
  h.session.disconnected(3, h.now);
  h.collect();
  CHECK(h.difficulty_to(1) == std::vector<Difficulty>{two});
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{two});
  CHECK(h.session.difficulty() == two);
}

// design-extras-same-in-every-game-0153 P1: a scene's extra enemies are planned with one number in every game.
TEST_CASE("scene enemies: a scene's count is the first above 100% and stays while anyone is in it") {
  using Told = std::vector<SceneEnemies>;
  Harness h;
  h.join(1, "Link");
  CHECK(h.scene_counts_to(1) == Told{SceneEnemies{}});  // this server says them
  CHECK_FALSE(h.difficulty_first.contains(1));          // said before any count was
  h.join(2, "Zelda");
  CHECK_FALSE(h.difficulty_first.contains(2));
  h.receive(1, sample_in("Field"), kChannelPlayerSamples);
  h.receive(2, sample_in("Field"), kChannelPlayerSamples);
  h.clear();

  SUBCASE("a third joins: the scene keeps 125 for all, a scene entered empty gets 150") {
    h.join(3, "Saria");
    CHECK(h.session.difficulty().values.count_pct == 150);
    CHECK(h.scene_counts_to(1).empty());
    CHECK(h.scene_counts_to(2).empty());
    h.clear();
    h.receive(3, sample_in("Lake"), kChannelPlayerSamples);
    CHECK(h.scene_counts_to(3) == Told{{"Lake", 150}});  // once
    h.clear();
    h.receive(3, sample_in("Field"), kChannelPlayerSamples);
    CHECK(h.scene_counts_to(3) == Told{{"Field", 125}});
    h.receive(3, present_in("Field", {}), kChannelOwnership);
    CHECK(h.scene_counts_to(3).size() == 1);
    // It leaves the session: nobody is told a thing, the scene keeps its number.
    h.clear();
    h.session.disconnected(3, h.now);
    h.collect();
    CHECK(h.scene_counts.empty());
  }
  SUBCASE("the last one out: forgotten, the next entry takes the count then") {
    h.receive(1, sample_in("Lake"), kChannelPlayerSamples);
    h.join(3, "Saria");
    h.receive(2, sample_in("Lake"), kChannelPlayerSamples);
    CHECK(h.scene_counts_to(2) == Told{{"Lake", 125}});
    h.clear();
    h.receive(2, sample_in("Field"), kChannelPlayerSamples);
    CHECK(h.scene_counts_to(2) == Told{{"Field", 150}});
  }
  SUBCASE("lowered to 100: a scene with players keeps its number, one entered now has none") {
    h.receive(1, Difficulty{0, false, DifficultyPreset::normal, {}}, kChannelSession);
    CHECK(h.session.difficulty().values.count_pct == 100);
    CHECK(h.scene_counts.empty());
    h.receive(2, sample_in("Lake"), kChannelPlayerSamples);
    CHECK(h.scene_counts_to(2) == Told{{"Lake", 0}});
    h.receive(2, sample_in("Field"), kChannelPlayerSamples);
    CHECK(h.scene_counts_to(2).back() == SceneEnemies{"Field", 125});
  }
  SUBCASE("the same scene loaded again: told again, once") {
    h.receive(2, present_in("Field", {}), kChannelOwnership);  // (its entry is done)
    CHECK(h.scene_counts_to(2).empty());
    h.receive(2, PlayerStatus{0, status::loading}, kChannelSession);
    h.receive(2, PlayerStatus{0, 0}, kChannelSession);
    h.receive(2, present_in("Field", {}), kChannelOwnership);
    h.receive(2, present_in("Field", {}), kChannelOwnership);
    CHECK(h.scene_counts_to(2) == Told{{"Field", 125}});
    CHECK(h.scene_counts_to(1).empty());
  }
  SUBCASE("to the title and back into the same scene: the old number is taken back, the entry tells the new one") {
    h.receive(1, sample_in("Lake"), kChannelPlayerSamples);
    h.receive(2, present_in("Field", {}), kChannelOwnership);
    h.join(3, "Saria");
    h.clear();
    h.receive(2, present_in("", {}), kChannelOwnership);
    CHECK(h.scene_counts_to(2) == Told{SceneEnemies{}});
    h.clear();
    h.receive(2, present_in("Field", {}), kChannelOwnership);
    CHECK(h.scene_counts_to(2) == Told{{"Field", 150}});
  }
  SUBCASE("a game cannot say it") {
    h.receive(2, SceneEnemies{"Field", 300}, kChannelSession);
    CHECK(h.scene_counts.empty());
    h.join(3, "Saria");
    h.receive(3, sample_in("Field"), kChannelPlayerSamples);
    CHECK(h.scene_counts_to(3).back() == SceneEnemies{"Field", 125});
  }
}

TEST_CASE("scene enemies: a scene at 100% with players gets its number when the count rises, the same for all") {
  using Told = std::vector<SceneEnemies>;
  Harness h;
  h.join(1, "Link");
  h.receive(1, sample_in("Field"), kChannelPlayerSamples);
  CHECK(h.scene_counts_to(1) == Told{SceneEnemies{}, {"Field", 0}});  // alone: the game as it is
  h.clear();
  h.join(2, "Zelda");
  CHECK(h.scene_counts_to(1) == Told{{"Field", 125}});
  h.receive(2, sample_in("Field"), kChannelPlayerSamples);
  CHECK(h.scene_counts_to(2) == Told{SceneEnemies{}, {"Field", 125}});
  // The host's level too, for a scene with two players at 100%.
  Harness g;
  g.join(1, "Link");
  g.receive(1, Difficulty{0, false, DifficultyPreset::normal, {}}, kChannelSession);
  g.join(2, "Zelda");
  g.receive(1, sample_in("Field"), kChannelPlayerSamples);
  g.receive(2, sample_in("Field"), kChannelPlayerSamples);
  g.clear();
  g.receive(1, Difficulty{0, false, DifficultyPreset::hard, {}}, kChannelSession);
  CHECK(g.scene_counts_to(1) == Told{{"Field", 150}});
  CHECK(g.scene_counts_to(2) == Told{{"Field", 150}});
}

// The owner (2026-11-25): the host picks the difficulty when making the lobby (HosCoopHostOptions::difficulty,
// coop_server --difficulty): in force from the first player on, and the lobby's again when the session empties.
TEST_CASE("difficulty: the lobby's choice from the start, and again when the session empties") {
  SessionConfig config;
  config.difficulty.auto_scale = false;
  config.difficulty.preset = DifficultyPreset::hard;
  Harness h(config);
  CHECK(h.session.difficulty_choice() == config.difficulty);
  h.join(1, "Link");
  const Difficulty hard{0, false, DifficultyPreset::hard, {200, 150, 150, 200, 150}};
  CHECK(h.difficulty_to(1) == std::vector<Difficulty>{hard});   // (the first player, the host, is told it at join)
  h.clear();
  h.join(2, "Zelda");
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{hard});   // (fixed: the second player changes nothing)
  CHECK(h.difficulty_to(1).empty());
  // The host changes it in the session; the session empties: the lobby's again.
  h.receive(1, Difficulty{0, false, DifficultyPreset::easy, {}}, kChannelSession);
  CHECK(h.session.difficulty().preset == DifficultyPreset::easy);
  h.session.disconnected(2, h.now);
  h.session.disconnected(1, h.now);
  h.collect();
  CHECK(h.session.difficulty_choice() == config.difficulty);
  // Custom values past a slider's end are kept within it (the module clamps them too).
  SessionConfig wild;
  wild.difficulty.auto_scale = false;
  wild.difficulty.preset = DifficultyPreset::custom;
  wild.difficulty.custom = {900, 10, 100, 900, 10};
  Harness w(wild);
  CHECK(w.session.difficulty().values == DifficultyValues{500, 25, 100, 500, 25});
}

TEST_CASE("difficulty: without scaling the host's choice is fixed, whoever joins or leaves") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  // A guest cannot: it is told what is in force, nobody else hears of it.
  h.receive(2, Difficulty{0, false, DifficultyPreset::hard, {}}, kChannelSession);
  const Difficulty two{0, true, DifficultyPreset::normal, auto_difficulty(2)};
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{two});
  CHECK(h.difficulty_to(1).empty());
  CHECK(h.sent.empty());
  CHECK(h.session.stats().difficulty_refused == 1);
  // The host can, for everyone.
  h.clear();
  h.receive(1, Difficulty{0, false, DifficultyPreset::hard, {}}, kChannelSession);
  const Difficulty hard{1, false, DifficultyPreset::hard, {200, 150, 150, 200, 150}};
  CHECK(h.difficulty_to(1) == std::vector<Difficulty>{hard});
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{hard});
  CHECK(h.session.difficulty() == hard);
  // The same again changes nothing: only the host hears back.
  h.clear();
  h.receive(1, Difficulty{0, false, DifficultyPreset::hard, {}}, kChannelSession);
  CHECK(h.difficulty_to(1) == std::vector<Difficulty>{hard});
  CHECK(h.difficulty_to(2).empty());
  // A newcomer learns it at join; the others are told nothing, it did not change.
  h.clear();
  h.join(3, "Saria");
  CHECK(h.difficulty_to(3) == std::vector<Difficulty>{hard});
  CHECK(h.difficulty_to(1).empty());
  CHECK(h.difficulty_to(2).empty());
  // Nor does a leave change it, the host's own included: the next host keeps it.
  h.clear();
  h.session.disconnected(3, h.now);
  h.session.disconnected(1, h.now);
  h.collect();
  CHECK(h.difficulty_to(2).empty());
  CHECK(h.session.difficulty() == hard);
  CHECK(h.session.host() == 2);
  // The new host sets the sliders.
  h.clear();
  h.receive(2, Difficulty{0, false, DifficultyPreset::custom, {}, {325, 75, 250, 400, 50}}, kChannelSession);
  // The bosses' own values are kept as set, to joiners too.
  const Difficulty custom{2, false, DifficultyPreset::custom, {325, 75, 250, 400, 50}, {325, 75, 250, 400, 50}};
  const DifficultyValues mine = custom.custom;
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{custom});
  h.clear();
  h.join(4, "Darunia");
  CHECK(h.difficulty_to(4) == std::vector<Difficulty>{custom});
  CHECK(h.difficulty_to(2).empty());
  // Back to the automatic scaler: the values follow the players again.
  h.clear();
  h.receive(2, Difficulty{0, true, DifficultyPreset::normal, {}}, kChannelSession);
  const Difficulty automatic{2, true, DifficultyPreset::normal, auto_difficulty(2), mine};
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{automatic});
  CHECK(h.difficulty_to(4) == std::vector<Difficulty>{automatic});
  h.clear();
  h.join(5, "Ruto");
  const Difficulty grown{2, true, DifficultyPreset::normal, auto_difficulty(3), mine};
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{grown});
  CHECK(h.difficulty_to(5) == std::vector<Difficulty>{grown});
  // A preset after the sliders, then custom with new sliders.
  h.clear();
  h.receive(2, Difficulty{0, false, DifficultyPreset::easy, {}, {500, 400, 300}}, kChannelSession);   // (not custom: not read)
  CHECK(h.difficulty_to(5) == std::vector<Difficulty>{Difficulty{2, false, DifficultyPreset::easy, {75, 50, 100, 75, 50}, mine}});
  h.clear();
  h.receive(2, Difficulty{0, false, DifficultyPreset::custom, {}, {100, 100, 300}}, kChannelSession);
  CHECK(h.difficulty_to(5) == std::vector<Difficulty>{Difficulty{2, false, DifficultyPreset::custom, {100, 100, 300, 100, 100}, {100, 100, 300, 100, 100}}});
  // Everyone leaves: the next session starts automatic again.
  for (ConnectionId id : {2u, 4u, 5u}) h.session.disconnected(id, h.now);
  h.collect();
  CHECK(h.session.difficulty() == Difficulty{});
  h.clear();
  h.join(6, "Nabooru");
  CHECK(h.difficulty_to(6) == std::vector<Difficulty>{Difficulty{}});
}

// design-ngplus-dedicated-0153: the host's New Game+ level is its MOD_DATA "coop" "ngplus", on every server with a host.
TEST_CASE("ngplus: the host's level counts for everyone, a guest's changes nothing") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  const auto say = [&](ConnectionId id, std::vector<std::uint8_t> value) {
    h.clear();
    h.now += 1'000'000;
    h.receive(id, ModData{0, "coop", "ngplus", std::move(value)}, kChannelSession);
  };
  const Difficulty plain{0, true, DifficultyPreset::normal, auto_difficulty(2)};
  const auto at = [](std::uint8_t level, std::size_t players) {
    return Difficulty{0, true, DifficultyPreset::normal, ngplus_difficulty(auto_difficulty(players), level)};
  };
  say(2, {9});
  CHECK(h.difficulties.empty());
  CHECK(h.session.ngplus_now() == 0);
  say(1, {3});
  CHECK(h.session.ngplus_now() == 3);
  CHECK(h.difficulty_to(1) == std::vector<Difficulty>{at(3, 2)});
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{at(3, 2)});
  say(1, {3});  // the same again: nothing told
  CHECK(h.difficulties.empty());
  h.clear();
  h.join(3, "Saria");  // a joiner's first DIFFICULTY holds it
  CHECK(h.difficulty_to(3) == std::vector<Difficulty>{at(3, 3)});
  h.session.disconnected(3, h.now);
  h.collect();
  say(1, {});  // off
  CHECK(h.difficulty_to(1) == std::vector<Difficulty>{plain});
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{plain});
  say(1, {200});  // past the highest: the highest
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{at(kMaxNgPlus, 2)});
  say(1, {0});  // no level, and a value that is not one byte
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{plain});
  say(1, {2, 2});
  CHECK(h.difficulties.empty());
  CHECK(h.session.ngplus_now() == 0);
}

TEST_CASE("ngplus: the next host's own level counts from the change of host, told once") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.receive(1, ModData{0, "coop", "ngplus", {1}}, kChannelSession);
  h.receive(2, ModData{0, "coop", "ngplus", {4}}, kChannelSession);
  CHECK(h.session.ngplus_now() == 1);
  h.clear();
  h.session.disconnected(1, h.now);
  h.collect();
  CHECK(h.session.host() == 2);
  CHECK(h.session.ngplus_now() == 4);
  const Difficulty now{0, true, DifficultyPreset::normal, ngplus_difficulty(auto_difficulty(2), 4)};
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{now});
  CHECK(h.difficulty_to(3) == std::vector<Difficulty>{now});
  // Everyone leaves: the next group starts without it.
  h.session.disconnected(2, h.now);
  h.session.disconnected(3, h.now);
  h.collect();
  CHECK(h.session.ngplus_now() == 0);
  h.clear();
  h.join(4, "Darunia");
  CHECK(h.difficulty_to(4) == std::vector<Difficulty>{Difficulty{}});
}

TEST_CASE("ngplus: on a server with no hosting game no player's level counts") {
  SessionConfig config;
  config.dedicated = true;
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(1, ModData{0, "coop", "ngplus", {3}}, kChannelSession);
  CHECK(h.session.ngplus_now() == 0);
  CHECK(h.difficulties.empty());
  CHECK(messages_to<ModData>(h, 2).size() == 1);  // kept and relayed as any value
}

TEST_CASE("ngplus: a boss fight's values hold the host's level, also changed mid-fight") {
  Harness h;
  h.join(1, "Link");
  h.receive(1, ModData{0, "coop", "ngplus", {1}}, kChannelSession);
  h.receive(1, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  h.receive(1, BossRoom{0, "InsideTheDekuTree", 0, BossState::in_room}, kChannelSession);
  h.clear();
  h.receive(1, BossDifficulty{}, kChannelSession);
  const auto fight = [](std::uint8_t level) {
    const DifficultyValues v = ngplus_difficulty({}, level);
    return BossDifficulty{1, v.boss_hp_pct, v.boss_damage_pct};
  };
  CHECK(messages_to<BossDifficulty>(h, 1) == std::vector<BossDifficulty>{fight(1)});
  h.clear();
  h.receive(1, ModData{0, "coop", "ngplus", {2}}, kChannelSession);
  CHECK(messages_to<BossDifficulty>(h, 1) == std::vector<BossDifficulty>{fight(2)});
}

TEST_CASE("difficulty: a scaled level grows with a join mid-game and shrinks with a leave, Custom kept") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(1, Difficulty{0, true, DifficultyPreset::hard, {}}, kChannelSession);
  const DifficultyValues level = preset_difficulty(DifficultyPreset::hard);
  const Difficulty two{1, true, DifficultyPreset::hard, scaled_difficulty(level, auto_difficulty(2))};
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{two});
  h.clear();
  h.join(3, "Saria");
  const Difficulty three{1, true, DifficultyPreset::hard, scaled_difficulty(level, auto_difficulty(3))};
  CHECK(h.difficulty_to(3) == std::vector<Difficulty>{three});
  CHECK(h.difficulty_to(1) == std::vector<Difficulty>{three});
  h.clear();
  h.session.disconnected(3, h.now);
  h.collect();
  CHECK(h.difficulty_to(1) == std::vector<Difficulty>{two});
  // Scaling off: the level's own values.
  h.clear();
  h.receive(1, Difficulty{0, false, DifficultyPreset::hard, {}}, kChannelSession);
  CHECK(h.difficulty_to(2) == std::vector<Difficulty>{Difficulty{1, false, DifficultyPreset::hard, level}});
}

TEST_CASE("multiplayer fights: only the host changes the option, a newcomer learns it, an empty session goes back") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  CHECK(messages_of<EnhanceMode>(h, 2).empty());   // off: not told
  h.clear();
  h.receive(2, EnhanceMode{0, true}, kChannelSession);
  CHECK_FALSE(h.session.enhance());
  CHECK(only_message_to<EnhanceMode>(h, 2) == EnhanceMode{0, false});
  CHECK(h.to(1).empty());
  CHECK(h.session.stats().enhance_mode_refused == 1);
  h.clear();
  h.receive(1, EnhanceMode{0, true}, kChannelSession);
  CHECK(only_message_to<EnhanceMode>(h, 1) == EnhanceMode{1, true});
  CHECK(only_message_to<EnhanceMode>(h, 2) == EnhanceMode{1, true});
  h.join(3, "Saria");
  CHECK(messages_of<EnhanceMode>(h, 3) == std::vector<EnhanceMode>{EnhanceMode{1, true}});
  for (ConnectionId id : {1u, 2u, 3u}) h.session.disconnected(id, h.now);
  h.collect();
  CHECK_FALSE(h.session.enhance());
}

TEST_CASE("multiplayer fights: the first game's start fixes a boss fight for everyone until all have left") {
  SessionConfig config;
  config.enhance = true;
  Harness h(config);
  for (ConnectionId id : {1u, 2u, 3u}) h.join(id, "Link" + std::to_string(id));
  const auto enter = [&](ConnectionId id) {
    h.receive(id, BossRoom{0, "InsideTheDekuTree", 0, BossState::in_room}, kChannelSession);
  };
  const auto ask = [&](ConnectionId id) {
    h.clear();
    h.receive(id, EnhanceFight{EnhanceKind::boss_room, 0, EnhanceState::start, false, 0}, kChannelSession);
    for (ConnectionId other : {1u, 2u, 3u}) {
      if (other != id) CHECK(messages_of<EnhanceFight>(h, other).empty());   // (the asker alone)
    }
    return only_message_to<EnhanceFight>(h, id);
  };
  const auto fixed = [](bool on, std::uint8_t players) {
    return EnhanceFight{EnhanceKind::boss_room, 0, EnhanceState::start, on, players};
  };
  h.receive(1, EnhanceFight{EnhanceKind::boss_room, 0, EnhanceState::start, false, 0}, kChannelSession);
  h.receive(1, EnhanceFight{EnhanceKind::boss_room, 0, EnhanceState::over, false, 0}, kChannelSession);
  CHECK(messages_of<EnhanceFight>(h, 1).empty());   // not in that room: no answer, no fight made
  CHECK(h.session.enhance_fights() == 0);
  enter(1);
  enter(2);
  CHECK(ask(1) == fixed(true, 2));
  // The host turns it off and a third comes in mid-fight: this fight keeps its values, for the newcomer too.
  h.receive(1, EnhanceMode{0, false}, kChannelSession);
  enter(3);
  CHECK(ask(3) == fixed(true, 2));
  CHECK(ask(2) == fixed(true, 2));
  // A leaver changes nothing; a game whose copy is over is out of it; the last one ends it.
  h.session.disconnected(2, h.now);
  h.collect();
  CHECK(ask(1) == fixed(true, 2));
  h.receive(1, EnhanceFight{EnhanceKind::boss_room, 0, EnhanceState::over, false, 0}, kChannelSession);
  CHECK(h.session.enhance_fights() == 1);
  h.session.disconnected(3, h.now);
  h.collect();
  CHECK(h.session.enhance_fights() == 0);
  CHECK(ask(1) == fixed(false, 1));   // the next fight: alone, and off
}

TEST_CASE("multiplayer fights: a start before the player's place is known waits for it, after a reconnect too") {
  SessionConfig config;
  config.enhance = true;
  for (const EnhanceKind kind : {EnhanceKind::boss_room, EnhanceKind::enemy}) {
    for (const bool restart : {false, true}) {   // (a restarted server: nobody else is back yet)
      CAPTURE(static_cast<int>(kind));
      CAPTURE(restart);
      Harness h(config);
      const auto enter = [&](ConnectionId id) {
        if (kind == EnhanceKind::boss_room) {
          h.receive(id, BossRoom{0, "ForestTemple", 3, BossState::in_room}, kChannelSession);
        } else {
          PlayerSample there;
          there.time.server_time_us = 1;
          there.scene = "InsideGanonCastle";
          h.receive(id, there, kChannelPlayerSamples);
        }
      };
      const auto say = [&](ConnectionId id, EnhanceState state, bool on = false, std::uint8_t players = 16) {
        h.receive(id, EnhanceFight{kind, 3, state, on, players}, kChannelSession);
      };
      const EnhanceFight on{kind, 3, EnhanceState::start, true, 2};
      h.join(1, "Link");
      if (!restart) {
        h.join(2, "Zelda");
        enter(1);
        enter(2);
        say(1, EnhanceState::start);
        say(2, EnhanceState::start);
        say(1, EnhanceState::hurt);
        h.session.disconnected(2, h.now);
        h.join(3, "Zelda");
      }
      const ConnectionId back = restart ? 1 : 3;
      h.clear();
      say(back, EnhanceState::start, restart, restart ? 2 : 16);   // (one that never had its answer, or one that had)
      say(back, EnhanceState::hurt);
      CHECK(messages_of<EnhanceFight>(h, back).empty());
      enter(back);
      CHECK(only_message_to<EnhanceFight>(h, back) == on);
      h.join(4, "Saria");   // a newcomer gets the same
      enter(4);
      h.clear();
      say(4, EnhanceState::start);
      CHECK(only_message_to<EnhanceFight>(h, 4) == on);
    }
  }
}

TEST_CASE("multiplayer fights: a player ahead of the group gets the group's fight until the first damage") {
  SessionConfig config;
  config.enhance = true;
  for (const EnhanceKind kind : {EnhanceKind::boss_room, EnhanceKind::enemy}) {
    for (const bool hurt : {false, true}) {
      Harness h(config);
      for (ConnectionId id : {1u, 2u, 3u}) h.join(id, "Link" + std::to_string(id));
      const auto start = [&](ConnectionId id) {
        if (kind == EnhanceKind::boss_room) {
          h.receive(id, BossRoom{0, "ForestTemple", 3, BossState::in_room}, kChannelSession);
        } else {
          PlayerSample there;
          there.time.server_time_us = 1;
          there.scene = "InsideGanonCastle";
          h.receive(id, there, kChannelPlayerSamples);
        }
        h.clear();
        h.receive(id, EnhanceFight{kind, 3, EnhanceState::start, false, 16}, kChannelSession);
      };
      const auto answer = [&](bool on, std::uint8_t players) {
        return EnhanceFight{kind, 3, EnhanceState::start, on, players};
      };
      start(1);
      CHECK(only_message_to<EnhanceFight>(h, 1) == answer(false, 1));
      if (hurt) h.receive(1, EnhanceFight{kind, 3, EnhanceState::hurt, false, 0}, kChannelSession);
      start(2);
      if (hurt) {  // too late: one player's fight for everyone
        CHECK(only_message_to<EnhanceFight>(h, 2) == answer(false, 1));
        CHECK(messages_of<EnhanceFight>(h, 1).empty());
        continue;
      }
      CHECK(only_message_to<EnhanceFight>(h, 1) == answer(true, 2));
      CHECK(only_message_to<EnhanceFight>(h, 2) == answer(true, 2));
      h.receive(2, EnhanceFight{kind, 3, EnhanceState::hurt, false, 0}, kChannelSession);
      start(3);  // a late joiner changes nothing
      CHECK(only_message_to<EnhanceFight>(h, 3) == answer(true, 2));
      CHECK(messages_of<EnhanceFight>(h, 1).empty());
    }
  }
}

TEST_CASE("party wait: off unless chosen, only the host changes it, a newcomer learns it, an empty session goes back") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  CHECK(messages_of<PartyWaitMode>(h, 2).empty());   // off: not told (every game starts with it off)
  h.clear();
  h.receive(2, PartyWaitMode{0, true}, kChannelSession);  // a guest cannot
  CHECK_FALSE(h.session.party_wait());
  CHECK(only_message_to<PartyWaitMode>(h, 2) == PartyWaitMode{0, false});
  CHECK(h.to(1).empty());
  CHECK(h.session.stats().party_wait_mode_refused == 1);
  h.clear();
  h.receive(1, PartyWaitMode{0, true}, kChannelSession);
  CHECK(h.session.party_wait());
  CHECK(only_message_to<PartyWaitMode>(h, 1) == PartyWaitMode{1, true});
  CHECK(only_message_to<PartyWaitMode>(h, 2) == PartyWaitMode{1, true});
  h.clear();
  h.join(3, "Saria");
  CHECK(messages_of<PartyWaitMode>(h, 3) == std::vector<PartyWaitMode>{PartyWaitMode{1, true}});
  for (ConnectionId id : {1u, 2u, 3u}) h.session.disconnected(id, h.now);
  h.collect();
  CHECK_FALSE(h.session.party_wait());
}

TEST_CASE("pvp: only the host changes it, for everyone, and an empty session goes back") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(2, PvpMode{0, true}, kChannelSession);  // a guest cannot
  CHECK_FALSE(h.session.pvp());
  CHECK(only_message_to<PvpMode>(h, 2) == PvpMode{0, false});
  CHECK(h.to(1).empty());
  CHECK(h.session.stats().pvp_mode_refused == 1);
  h.clear();
  h.receive(1, PvpMode{0, true}, kChannelSession);
  CHECK(h.session.pvp());
  CHECK(only_message_to<PvpMode>(h, 1) == PvpMode{1, true});
  CHECK(only_message_to<PvpMode>(h, 2) == PvpMode{1, true});
  // A newcomer learns it at join.
  h.clear();
  h.join(3, "Saria");
  CHECK(messages_of<PvpMode>(h, 3) == std::vector<PvpMode>{PvpMode{1, true}});
  // Everyone leaves: the next session starts from the server's own value.
  for (ConnectionId id : {1u, 2u, 3u}) h.session.disconnected(id, h.now);
  h.collect();
  CHECK_FALSE(h.session.pvp());
}

TEST_CASE("dbno: on by default and told at join, only the host changes it") {
  Harness h;
  CHECK(h.session.dbno().on);
  h.join(1, "Link");
  h.join(2, "Zelda");
  CHECK(messages_of<DbnoMode>(h, 2) == std::vector<DbnoMode>{DbnoMode{}});
  h.clear();
  DbnoMode want{0, true, 60, 20, 8};
  h.receive(2, want, kChannelSession);  // a guest cannot
  CHECK(h.session.dbno() == DbnoMode{});
  CHECK(only_message_to<DbnoMode>(h, 2) == DbnoMode{});
  CHECK(h.to(1).empty());
  CHECK(h.session.stats().dbno_mode_refused == 1);
  h.clear();
  h.receive(1, want, kChannelSession);
  const DbnoMode set{1, true, 60, 20, 8};
  CHECK(h.session.dbno() == set);
  CHECK(only_message_to<DbnoMode>(h, 1) == set);
  CHECK(only_message_to<DbnoMode>(h, 2) == set);
  // The same again: only the host is answered.
  h.clear();
  h.receive(1, want, kChannelSession);
  CHECK(only_message_to<DbnoMode>(h, 1) == set);
  CHECK(h.to(2).empty());
  h.clear();
  h.join(3, "Saria");
  CHECK(messages_of<DbnoMode>(h, 3) == std::vector<DbnoMode>{set});
  for (ConnectionId id : {1u, 2u, 3u}) h.session.disconnected(id, h.now);
  h.collect();
  CHECK(h.session.dbno() == DbnoMode{});
}

TEST_CASE("dbno: --dbno off is told at join as off") {
  SessionConfig config;
  config.dbno.on = false;
  Harness h(config);
  h.join(1, "Link");
  CHECK(messages_of<DbnoMode>(h, 1) == std::vector<DbnoMode>{DbnoMode{0, false}});
}

TEST_CASE("dbno: a revive goes to its downed player only, while the mode is on") {
  SessionConfig config;
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  h.receive(2, DbnoRevive{0, 1, true}, kChannelOwnership);
  CHECK(only_message_to<DbnoRevive>(h, 1) == DbnoRevive{2, 1, true});
  CHECK(h.to(3).empty());
  CHECK(h.session.stats().dbno_revives_relayed == 1);
  h.clear();
  h.receive(2, DbnoRevive{0, 2, true}, kChannelOwnership);  // itself
  h.receive(2, DbnoRevive{0, 4, true}, kChannelOwnership);  // nobody
  CHECK(h.sent.empty());
  CHECK(h.session.stats().dbno_revives_dropped == 2);
  h.receive(1, DbnoMode{0, false}, kChannelSession);
  h.clear();
  h.receive(2, DbnoRevive{0, 1, true}, kChannelOwnership);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().dbno_revives_dropped == 3);
}

TEST_CASE("dbno: a state is relayed to everyone else") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 63}, kChannelSession);
  // (protocol 26: the downed game's hold is relayed as it told it)
  CHECK(only_message_to<DbnoStatus>(h, 2) == DbnoStatus{1, DbnoState::downed, 400, 0, 0, 63});
  CHECK(h.to(1).empty());
}

TEST_CASE("dbno: a threat and a spectating state are relayed to everyone else") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  h.receive(1, DbnoThreat{0, true}, kChannelSession);
  CHECK(only_message_to<DbnoThreat>(h, 2) == DbnoThreat{1, true});
  CHECK(only_message_to<DbnoThreat>(h, 3) == DbnoThreat{1, true});
  CHECK(h.to(1).empty());
  h.clear();
  h.receive(2, DbnoStatus{0, DbnoState::spectating, 0, 0, 0}, kChannelSession);
  CHECK(only_message_to<DbnoStatus>(h, 1) == DbnoStatus{2, DbnoState::spectating, 0, 0, 0});
  CHECK(h.to(2).empty());
}

TEST_CASE("dbno: a downed owner gives its enemy up, even in a fight, and is not given one") {
  OwnerHarness h;
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // a fight
  SUBCASE("downed") {
    h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
    h.run(250'000);
    CHECK(h.asks() == 1);
  }
  SUBCASE("spectating: as downed") {
    h.receive(1, DbnoStatus{0, DbnoState::spectating, 0, 0, 0}, kChannelSession);
    h.run(250'000);
    CHECK(h.asks() == 1);
  }
  SUBCASE("up again before: it stays") {
    h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
    h.receive(1, DbnoStatus{0, DbnoState::up, 0, 0, 0}, kChannelSession);
    h.run(250'000);
    CHECK(h.asks() == 0);
  }
  SUBCASE("everyone else is downed too: it stays") {
    h.receive(2, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
    h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
    h.run(kSecond);
    CHECK(h.asks() == 0);
  }
}

TEST_CASE("dbno: a downed player is not given an enemy by the distance rule") {
  OwnerHarness h;
  h.stand(1, 50);
  h.stand(2, 5);
  h.receive(2, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
  h.run(5 * kSecond);
  CHECK(h.asks() == 0);
}

TEST_CASE("mods: each player's list is passed on and given to joiners, and shared settings only from the host") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  const ModList link{0, {{"rando", "1.0", {}}}};
  h.receive(1, link, kChannelSession);
  CHECK(only_message_to<ModList>(h, 2) == ModList{1, link.mods});
  CHECK(messages_to<ModList>(h, 1).empty());
  h.receive(2, ModList{}, kChannelSession);
  CHECK(only_message_to<ModList>(h, 1) == ModList{2, {}});

  h.clear();
  const ModSettings seed{0, {{"rando", "seed", "AB12"}}};
  h.receive(2, seed, kChannelSession);  // a guest's are dropped
  CHECK(h.sent.empty());
  CHECK(h.session.stats().mod_settings_refused == 1);
  h.receive(1, seed, kChannelSession);
  CHECK(only_message_to<ModSettings>(h, 2) == ModSettings{1, seed.settings});

  // A newcomer gets both lists and the host's settings.
  h.clear();
  h.join(3, "Saria");
  CHECK(messages_to<ModList>(h, 3) == std::vector<ModList>{ModList{1, link.mods}, ModList{2, {}}});
  CHECK(messages_to<ModSettings>(h, 3) == std::vector<ModSettings>{ModSettings{1, seed.settings}});
  // A list of a player who left is not given.
  h.session.disconnected(2, h.now);
  h.collect();
  h.clear();
  h.join(4, "Ruto");
  CHECK(messages_to<ModList>(h, 4) == std::vector<ModList>{ModList{1, link.mods}});
  // Everyone leaves: the settings are forgotten.
  for (ConnectionId id : {1u, 3u, 4u}) h.session.disconnected(id, h.now);
  h.collect();
  h.clear();
  h.join(5, "Nabooru");
  CHECK(messages_to<ModSettings>(h, 5).empty());
}

// design-trial-six-merge-0153: the Trial of Courage features' own mod id beside "coop": no mod of that id is in any
// MOD_LIST, and the server needs none.
TEST_CASE("mod data: coop.trial is relayed, kept for a joiner beside coop's 8 keys, and cleared") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  for (int i = 0; i < 8; ++i) {
    h.now += kSecond;
    h.receive(1, ModData{0, "coop", "key" + std::to_string(i), {1}}, kChannelSession);
  }
  h.clear();
  h.now += kSecond;
  const std::vector<std::uint8_t> tally(64, 7);
  h.receive(1, ModData{0, "coop.trial", "tally", tally}, kChannelSession);
  CHECK(only_message_to<ModData>(h, 2) == ModData{1, "coop.trial", "tally", tally});
  CHECK(h.session.stats().mod_data_refused == 0);
  h.clear();
  h.join(3, "Saria");
  const auto told = messages_to<ModData>(h, 3);
  CHECK(told.size() == 9);
  CHECK(std::find(told.begin(), told.end(), ModData{1, "coop.trial", "tally", tally}) != told.end());
  h.clear();
  h.now += kSecond;
  h.receive(1, ModData{0, "coop.trial", "tally", {}}, kChannelSession);
  CHECK(only_message_to<ModData>(h, 2) == ModData{1, "coop.trial", "tally", {}});
}

// MOD_DATA (protocol 18, issue 250): each player's own values, kept by the server per player, mod and key.
TEST_CASE("mod data: relayed with the sender's number, kept for joiners, cleared, forgotten when the player leaves") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  const std::vector<std::uint8_t> malon{'m', 'a', 'l', 'o', 'n'};
  h.receive(2, ModData{0, "coop", "skin", malon}, kChannelSession);
  CHECK(only_message_to<ModData>(h, 1) == ModData{2, "coop", "skin", malon});
  CHECK(messages_to<ModData>(h, 2).empty());  // never back to the sender
  CHECK(h.session.stats().mod_data_relayed == 1);
  // The same value again changes nothing: not relayed.
  h.clear();
  h.now += kSecond;
  h.receive(2, ModData{0, "coop", "skin", malon}, kChannelSession);
  CHECK(messages_to<ModData>(h, 1).empty());
  // A player cannot speak for another: a claimed number is refused before it is read (check_received).
  h.now += kSecond;
  h.receive(1, ModData{2, "hello-mod", "wave", {1}}, kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().errors(Error::wrong_sender) == 1);
  // The server writes the sender's number.
  h.receive(1, ModData{0, "hello-mod", "wave", {1}}, kChannelSession);
  CHECK(only_message_to<ModData>(h, 2) == ModData{1, "hello-mod", "wave", {1}});

  // A joiner gets every value the others have.
  h.clear();
  h.join(3, "Saria");
  const auto told = messages_to<ModData>(h, 3);
  CHECK(told.size() == 2);
  CHECK(std::find(told.begin(), told.end(), ModData{2, "coop", "skin", malon}) != told.end());
  CHECK(std::find(told.begin(), told.end(), ModData{1, "hello-mod", "wave", {1}}) != told.end());

  // An empty value clears the key: relayed once, and a joiner no longer gets it.
  h.clear();
  h.now += kSecond;
  h.receive(1, ModData{0, "hello-mod", "wave", {}}, kChannelSession);
  CHECK(only_message_to<ModData>(h, 2) == ModData{1, "hello-mod", "wave", {}});
  h.clear();
  h.now += kSecond;
  h.receive(1, ModData{0, "hello-mod", "wave", {}}, kChannelSession);  // nothing to clear
  CHECK(h.sent.empty());
  // A player who leaves takes its values along.
  h.session.disconnected(2, h.now);
  h.collect();
  h.clear();
  h.join(4, "Ruto");
  CHECK(messages_to<ModData>(h, 4).empty());
}

TEST_CASE("mod data: at most 8 keys per mod, 16 mods per player, a burst of 4 sends then 4 a second") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  const auto send = [&](const std::string& mod, const std::string& key, std::vector<std::uint8_t> value) {
    h.now += kSecond;  // past the send budget
    h.clear();
    h.receive(1, ModData{0, mod, key, std::move(value)}, kChannelSession);
    return messages_to<ModData>(h, 2).size() == 1;
  };
  for (std::size_t k = 0; k < kMaxModDataKeysPerMod; ++k) CHECK(send("m", "k" + std::to_string(k), {1}));
  CHECK_FALSE(send("m", "k9", {1}));  // a 9th key
  CHECK(h.session.stats().mod_data_refused == 1);
  CHECK(send("m", "k0", {2}));        // a kept key still changes
  CHECK(send("m", "k0", {}));         // and a clear makes room
  CHECK(send("m", "k9", {1}));
  for (std::size_t m = 1; m < kMaxModDataMods; ++m) CHECK(send("mod" + std::to_string(m), "k", {1}));
  CHECK_FALSE(send("mod99", "k", {1}));  // a 17th mod
  CHECK(h.session.stats().mod_data_refused == 2);

  // The budget: 4 at once, then one each quarter second. A change over it is never lost (the game marks a sent
  // value as the server's and does not send it again): 20 sends bunched in one tick by a stall all arrive, in turn.
  h.now += kSecond;
  h.clear();
  const auto key_of = [](int i) { return std::pair<std::string, std::string>{"b" + std::to_string(i / 8), "k" + std::to_string(i % 8)}; };
  for (int i = 0; i < 20; ++i) {
    const auto [mod, key] = key_of(i);
    h.receive(2, ModData{0, mod, key, {static_cast<std::uint8_t>(i + 1)}}, kChannelSession);
  }
  CHECK(messages_to<ModData>(h, 1).size() == kModDataSendsPerSecond);
  CHECK(h.session.stats().mod_data_refused == 2);  // the budget refuses nothing
  CHECK(h.session.stats().mod_data_held == 16);
  // A held key that changes again goes once, with its newest value.
  h.receive(2, ModData{0, "b2", "k3", {77}}, kChannelSession);
  CHECK(h.session.stats().mod_data_held == 16);
  for (int step = 0; step < 16; ++step) {
    h.now += 1'000'000 / kModDataSendsPerSecond;
    h.session.tick(h.now);
    h.collect();
  }
  const auto told = messages_to<ModData>(h, 1);
  CHECK(told.size() == 20);
  for (int i = 0; i < 20; ++i) {
    const auto [mod, key] = key_of(i);
    const std::uint8_t value = i == 19 ? 77 : static_cast<std::uint8_t>(i + 1);
    CHECK(std::count(told.begin(), told.end(), ModData{2, mod, key, {value}}) == 1);
  }
  // A joiner gets the newest values too.
  h.clear();
  h.join(3, "Saria");
  const auto joiner = messages_to<ModData>(h, 3);
  CHECK(std::count(joiner.begin(), joiner.end(), ModData{2, "b2", "k3", {77}}) == 1);
  // A held clear goes as a clear.
  h.clear();
  h.now += kSecond;
  for (int i = 0; i < 5; ++i) {
    const auto [mod, key] = key_of(i);
    h.receive(2, ModData{0, mod, key, {}}, kChannelSession);
  }
  h.now += kSecond;
  h.session.tick(h.now);
  h.collect();
  const auto cleared = messages_to<ModData>(h, 1);
  CHECK(cleared.size() == 5);
  CHECK(std::count(cleared.begin(), cleared.end(), ModData{2, "b0", "k4", {}}) == 1);
}

TEST_CASE("mod data: what waits for the budget is bounded whatever a game sends, and the others end with what it keeps") {
  SessionConfig config;
  config.reliable_per_second = 100'000;  // the general rate must not be what holds the flood back
  config.bytes_per_second = 100u << 20;
  config.silence_timeout_us = 3600 * kSecond;
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  using Seen = std::map<std::pair<std::string, std::string>, std::vector<std::uint8_t>>;
  Seen seen, joiner;         // player 2's values in player 1's and player 3's game
  bool over_limits = false;  // a game held more of player 2 than a player may have
  const auto take = [&] {
    for (auto [id, values] : {std::pair<ConnectionId, Seen*>{1, &seen}, std::pair<ConnectionId, Seen*>{3, &joiner}}) {
      for (const ModData& d : messages_to<ModData>(h, id)) {
        if (d.value.empty()) values->erase({d.mod_id, d.key});
        else (*values)[{d.mod_id, d.key}] = d.value;
        std::map<std::string, std::size_t> keys;
        for (const auto& entry : *values) ++keys[entry.first.first];
        over_limits |= keys.size() > kMaxModDataMods || keys[d.mod_id] > kMaxModDataKeysPerMod;
      }
    }
    h.clear();
  };
  const auto send = [&](const std::string& mod, const std::string& key, std::vector<std::uint8_t> value) {
    h.receive(2, ModData{0, mod, key, std::move(value)}, kChannelSession);
  };
  const auto steps = [&](int count) {  // a budget slot each
    for (int i = 0; i < count; ++i) {
      h.now += 1'000'000 / kModDataSendsPerSecond;
      h.session.tick(h.now);
      h.collect();
      take();
    }
  };

  // New keys set and cleared without end: each frees its place in the store at once, so none may wait for ever.
  for (int i = 0; i < 10'000; ++i) {
    send("m", "k" + std::to_string(i), {1});
    send("m", "k" + std::to_string(i), {});
    h.now += 5'000;
    h.session.tick(h.now);
    h.collect();
    take();
  }
  CHECK(h.session.stats().mod_data_refused == 0);
  CHECK(h.session.stats().mod_data_held_most <= 2);
  send("m", "last", {9});
  steps(8);
  CHECK(seen == Seen{{{"m", "last"}, {9}}});  // and the next value does not wait behind them

  // A key that changes all the time does not keep a later one back; one that is back at what the others have goes not.
  const auto relayed = h.session.stats().mod_data_relayed;
  for (int i = 0; i < 4; ++i) send("m", "p" + std::to_string(i), {1});  // the burst
  send("m", "last", {10});
  send("m", "last", {9});
  send("m", "a", {1});
  send("m", "z", {1});
  for (std::uint8_t i = 2; i < 6; ++i) {
    send("m", "a", {i});
    steps(1);
  }
  CHECK(seen.contains({"m", "z"}));
  steps(4);
  CHECK(h.session.stats().mod_data_relayed - relayed <= 4 + 1 + 4);
  CHECK(seen[{"m", "a"}] == std::vector<std::uint8_t>{5});
  for (const char* key : {"last", "p0", "p1", "p2", "p3", "a", "z"}) send("m", key, {});
  steps(8);
  CHECK(seen.empty());

  // The most that can wait: every key the others have is cleared and as many new ones come, all at once.
  const auto each = [](const std::string& prefix, const auto& f) {
    for (std::size_t m = 0; m < kMaxModDataMods; ++m) {
      for (std::size_t k = 0; k < kMaxModDataKeysPerMod; ++k) f("w" + std::to_string(m), prefix + std::to_string(k));
    }
  };
  each("k", [&](const std::string& mod, const std::string& key) { send(mod, key, {1}); });
  steps(128);
  CHECK(seen.size() == 128);
  each("k", [&](const std::string& mod, const std::string& key) { send(mod, key, {}); });
  Seen kept;
  each("n", [&](const std::string& mod, const std::string& key) {
    send(mod, key, {2});
    kept[{mod, key}] = {2};
  });
  CHECK(h.session.stats().mod_data_refused == 0);
  CHECK(h.session.stats().mod_data_held_most > kMaxModDataHeld / 2);
  CHECK(h.session.stats().mod_data_held_most <= kMaxModDataHeld);
  steps(60);
  h.join(3, "Saria");  // gets what the others have; what still waits goes to it with them
  take();
  CHECK(joiner == seen);
  send("w0", "n0", {});  // still waited: never told, to the joiner neither
  kept.erase({"w0", "n0"});
  steps(256);
  CHECK(seen == kept);
  CHECK(joiner == kept);
  CHECK_FALSE(over_limits);
}

// Race mode (coop/protocol/race.hpp): the world stays in each game. 3 players, one joining mid-game.
TEST_CASE("race mode: no flag is relayed, kept or given to a joiner, chat still goes, on until the session empties") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.receive(1, FlagState{0, {flag(1, 1)}}, kChannelProgress);  // before race mode: kept by the server
  h.receive(1, ModSettings{0, {{"coop", "race", "on"}}}, kChannelSession);
  h.clear();

  h.receive(2, FlagSet{0, {flag(2, 1)}}, kChannelProgress);
  h.receive(1, FlagState{0, {flag(3, 1)}}, kChannelProgress);
  h.receive(1, FlagSnapshot{0, 1, {flag(4, 1)}}, kChannelProgress);
  h.receive(3, Chat{0, "go"}, kChannelSession);
  for (ConnectionId id : {1u, 2u, 3u}) {
    CHECK(messages_of<FlagSet>(h, id).empty());
    CHECK(messages_of<FlagState>(h, id).empty());
    CHECK(messages_of<FlagSnapshot>(h, id).empty());
    CHECK(messages_of<FlagOrigin>(h, id).empty());
  }
  CHECK(messages_of<Chat>(h, 1).size() == 1);
  CHECK(messages_of<Chat>(h, 2).size() == 1);
  CHECK(h.session.stats().race_dropped == 3);

  // A joiner mid-game: the host's settings (race on), and no table, kept before or not.
  h.clear();
  h.join(4, "Ruto");
  CHECK(messages_of<FlagSnapshot>(h, 4).empty());
  CHECK(messages_of<FlagState>(h, 4).empty());
  CHECK(messages_of<ModSettings>(h, 4) == std::vector<ModSettings>{ModSettings{1, {{"coop", "race", "on"}}}});

  // The host says off mid-session: nothing comes back until the session ends (no push, no pull).
  h.receive(1, ModSettings{0, {{"coop", "race", "off"}}}, kChannelSession);
  h.clear();
  h.receive(2, FlagSet{0, {flag(5, 1)}}, kChannelProgress);
  CHECK(messages_of<FlagSet>(h, 1).empty());

  // Everyone leaves: the next session shares again.
  for (ConnectionId id : {1u, 2u, 3u, 4u}) h.session.disconnected(id, h.now);
  h.collect();
  h.join(5, "Nabooru");
  h.join(6, "Impa");
  h.clear();
  h.receive(6, FlagSet{0, {flag(6, 1)}}, kChannelProgress);
  CHECK(messages_of<FlagSet>(h, 5).size() == 1);
}

// Seed gate (SessionConfig::seed_gate, docs/seed-gate.md): a joiner gets in only on the host's randomizer seed exactly.
namespace {
ModEntry gate_seed(const std::string& id, std::uint8_t hash) {
  ModEntry e{id, "", {}};
  e.hash[0] = hash;
  return e;
}

// Connects a player whose HELLO names `seeds`; what the server sent it.
std::vector<Sent> try_join(Harness& h, ConnectionId id, const std::string& name, std::vector<ModEntry> seeds) {
  h.connect(id);
  Hello hello = hello_from(name);
  hello.seeds = std::move(seeds);
  h.receive(id, hello, kChannelSession);
  return h.to(id);
}

std::optional<Refused> refused_of(const std::vector<Sent>& sent) {
  for (const Sent& s : sent) {
    if (const auto* r = std::get_if<Refused>(&s.message)) return *r;
  }
  return std::nullopt;
}

bool welcomed(const std::vector<Sent>& sent) {
  return std::any_of(sent.begin(), sent.end(), [](const Sent& s) { return std::holds_alternative<Welcome>(s.message); });
}
}  // namespace

TEST_CASE("seed gate: on the host's seed you join, and without it, with other files or with a seed of your own you are refused") {
  Harness h({}, false, /*seed_gate=*/true);
  h.join(1, "Link");  // the first player hosts: never checked
  const ModEntry seed = gate_seed("randomizer-abc", 5);
  h.receive(1, ModList{0, {ModEntry{"randomizer-abc", "1", seed.hash}, ModEntry{"skins", "2", {}}}}, kChannelSession);
  h.receive(1, ModSettings{0, {{"oot-remake-randomizer", "seed", "abc"}, {"oot-remake-randomizer", "preset", "default"},
                               {"coop", "race", "off"}}},
            kChannelSession);
  h.clear();

  CHECK(welcomed(try_join(h, 2, "Zelda", {seed})));

  const auto missing = refused_of(try_join(h, 3, "Saria", {}));
  REQUIRE(missing);
  CHECK(missing->reason == RefuseReason::wrong_world);
  REQUIRE(missing->world);
  CHECK(missing->world->mismatch == WorldMismatch::missing);
  CHECK(missing->world->host_name == "Link");
  CHECK(missing->world->host_seeds == std::vector<ModEntry>{seed});  // (only the seed, without its version)
  CHECK(missing->world->rando == std::vector<ModSetting>{{"oot-remake-randomizer", "seed", "abc"},
                                                         {"oot-remake-randomizer", "preset", "default"}});

  const auto other = refused_of(try_join(h, 4, "Darunia", {gate_seed("randomizer-abc", 6)}));
  REQUIRE(other);
  CHECK(other->world->mismatch == WorldMismatch::other_files);

  const auto extra = refused_of(try_join(h, 5, "Ruto", {seed, gate_seed("randomizer-xyz", 1)}));
  REQUIRE(extra);
  CHECK(extra->world->mismatch == WorldMismatch::extra);

  CHECK(h.session.player_count() == 2);
  CHECK(h.session.stats().world_refused == 3);
  // The players in heard of nobody refused.
  CHECK(messages_of<PlayerJoined>(h, 1).size() == 1);
}

TEST_CASE("enemy gate: only games with the host's enemy files join, the next host's after it leaves") {
  EnemyFiles files;
  files.built.fill(1);
  files.extra.fill(2);
  files.bits = EnemyFiles::kExtra;
  EnemyFiles other = files;
  other.extra[0] = 9;
  const auto join = [](Harness& h, ConnectionId id, const char* name, std::optional<EnemyFiles> enemies) {
    h.connect(id);
    Hello hello = hello_from(name);
    hello.enemies = std::move(enemies);
    h.receive(id, hello, kChannelSession);
    return h.to(id);
  };
  for (const std::optional<EnemyFiles>& host : {std::optional<EnemyFiles>(), std::optional(files)}) {
    CAPTURE(host.has_value());
    Harness h({}, false, /*seed_gate=*/true);
    CHECK(welcomed(join(h, 1, "Link", host)));   // the first player hosts: never checked
    // Its MOD_LIST is not in yet: the joiner waits, as for a seed, and is then checked.
    const auto early = join(h, 2, "Zelda", host);
    CHECK_FALSE(welcomed(early));
    CHECK_FALSE(refused_of(early));
    const auto wrong = join(h, 3, "Saria", other);
    CHECK_FALSE(refused_of(wrong));
    h.receive(1, ModList{0, {}}, kChannelSession);
    CHECK(welcomed(h.to(2)));
    const auto r = refused_of(h.to(3));
    REQUIRE(r);
    CHECK(r->reason == RefuseReason::wrong_world);
    REQUIRE(r->world);
    CHECK(r->world->mismatch == WorldMismatch::enemies);
    CHECK(r->world->host_name == "Link");
    CHECK(r->world->host_enemies == host);
    // The host has some and the joiner none, or the other way round.
    const auto lacks = refused_of(join(h, 4, "Darunia", host ? std::nullopt : std::optional(files)));
    REQUIRE(lacks);
    CHECK(lacks->world->mismatch == WorldMismatch::enemies);
    CHECK(h.session.stats().world_refused == 2);
    CHECK(h.session.player_count() == 2);
    // The host leaves: the next one's own files decide.
    h.receive(2, ModList{0, {}}, kChannelSession);
    h.session.disconnected(1, h.now);
    CHECK(welcomed(join(h, 5, "Ruto", host)));
  }
}

TEST_CASE("seed gate: a host on the base game takes only games on the base game") {
  Harness h({}, false, /*seed_gate=*/true);
  h.join(1, "Link");
  h.receive(1, ModList{0, {}}, kChannelSession);
  h.clear();
  CHECK(welcomed(try_join(h, 2, "Zelda", {})));
  const auto r = refused_of(try_join(h, 3, "Saria", {gate_seed("randomizer-abc", 5)}));
  REQUIRE(r);
  CHECK(r->reason == RefuseReason::wrong_world);
  CHECK(r->world->mismatch == WorldMismatch::extra);
  CHECK(r->world->host_seeds.empty());
  CHECK(r->world->rando.empty());
}

TEST_CASE("seed gate: a joiner waits for the host's seed check, then is let in, or refused when it does not come") {
  SessionConfig config;
  config.world_wait_us = 30'000'000;
  config.silence_timeout_us = 120'000'000;  // (the test's host sends no PONGs while the clock jumps)
  Harness h(config, false, /*seed_gate=*/true);
  h.join(1, "Link");  // its MOD_LIST has not come yet
  h.clear();
  const auto sent = try_join(h, 2, "Zelda", {gate_seed("randomizer-abc", 5)});
  CHECK_FALSE(welcomed(sent));
  CHECK_FALSE(refused_of(sent));
  const auto knocks = messages_of<JoinKnock>(h, 2);
  REQUIRE(knocks.size() == 1);
  CHECK(knocks[0].flags == join_knock::world);
  CHECK(knocks[0].wait_s == 30);
  CHECK(messages_of<JoinKnock>(h, 1).empty());  // the host is not asked
  CHECK(h.session.player_count() == 1);

  // The host's list, its seed's hash not known yet: still waiting.
  h.receive(1, ModList{0, {gate_seed("randomizer-abc", 0)}}, kChannelSession);
  CHECK_FALSE(welcomed(h.to(2)));
  // Hashed: Zelda has it, so she is let in.
  h.receive(1, ModList{0, {gate_seed("randomizer-abc", 5)}}, kChannelSession);
  CHECK(welcomed(h.to(2)));
  CHECK(h.session.player_count() == 2);
  CHECK(h.session.stats().world_waited == 1);

  // A host whose check never comes: refused after world_wait_us.
  Harness late(config, false, /*seed_gate=*/true);
  late.join(1, "Link");
  late.receive(1, ModList{0, {gate_seed("randomizer-abc", 0)}}, kChannelSession);
  late.clear();
  try_join(late, 2, "Zelda", {});
  late.now += 29'000'000;
  late.session.tick(late.now);
  late.collect();
  CHECK_FALSE(refused_of(late.to(2)));
  late.now += 1'000'000;
  late.session.tick(late.now);
  late.collect();
  const auto r = refused_of(late.to(2));
  REQUIRE(r);
  CHECK(r->reason == RefuseReason::world_not_ready);
  CHECK_FALSE(r->world);
  CHECK(late.session.stats().world_not_ready == 1);
}

TEST_CASE("seed gate: a waiting joiner is checked against the next host, or hosts itself when nobody is left") {
  Harness h({}, false, /*seed_gate=*/true);
  h.join(1, "Link");
  h.receive(1, ModList{0, {}}, kChannelSession);
  h.join(2, "Zelda");  // the base game, as the host
  h.receive(2, ModList{0, {}}, kChannelSession);
  // The host's list again, now with a seed still being hashed: a joiner waits.
  h.receive(1, ModList{0, {gate_seed("randomizer-abc", 0)}}, kChannelSession);
  h.clear();
  try_join(h, 3, "Saria", {});
  CHECK_FALSE(welcomed(h.to(3)));
  // Link leaves: Zelda hosts, and her list is known: Saria is on the same base game.
  h.session.disconnected(1, h.now);
  h.collect();
  CHECK(welcomed(h.to(3)));

  Harness alone({}, false, /*seed_gate=*/true);
  alone.join(1, "Link");
  alone.clear();
  try_join(alone, 2, "Zelda", {gate_seed("randomizer-abc", 5)});
  alone.session.disconnected(1, alone.now);
  alone.collect();
  const auto w = messages_of<Welcome>(alone, 2);
  REQUIRE(w.size() == 1);
  CHECK(w[0].players.empty());  // nobody left: she hosts her own seed
  CHECK(messages_of<Host>(alone, 2) == std::vector<Host>{Host{w[0].player_number}});
}

TEST_CASE("seed gate: checked before the host is asked to let a joiner in, and off lets everyone in") {
  SessionConfig config;
  config.approve_joins = true;
  Harness h(config, false, /*seed_gate=*/true);
  h.join(1, "Link");
  h.receive(1, ModList{0, {gate_seed("randomizer-abc", 5)}}, kChannelSession);
  h.clear();
  const auto r = refused_of(try_join(h, 2, "Zelda", {}));
  REQUIRE(r);
  CHECK(r->reason == RefuseReason::wrong_world);
  CHECK(messages_of<JoinKnock>(h, 1).empty());  // the host was never asked
  try_join(h, 3, "Saria", {gate_seed("randomizer-abc", 5)});
  CHECK(messages_of<JoinKnock>(h, 1).size() == 1);  // on the seed: now the host is asked

  Harness off;  // (the gate off)
  off.join(1, "Link");
  off.receive(1, ModList{0, {gate_seed("randomizer-abc", 5)}}, kChannelSession);
  off.clear();
  CHECK(welcomed(try_join(off, 2, "Zelda", {})));
}

// Issue 151 (fishing-3): a fish goes to the game whose lure is nearest it.
namespace {
FishLure lure_at(std::uint16_t cm, std::uint8_t flags = 0) {
  return FishLure{0, {FishLureEntry{placed(7), cm, flags}}};
}
}  // namespace

TEST_CASE("issue 151: a fish is moved by the lures, not by who stands near it") {
  OwnerHarness h;
  h.stand(1, 50);
  h.stand(2, 5);  // the distance rule would give an enemy to 2 after 3 s
  h.receive(1, lure_at(kFishLureNone), kChannelOwnership);
  h.receive(2, lure_at(kFishLureNone), kChannelOwnership);
  h.run(4 * kSecond);
  CHECK(h.asks() == 0);
  // 2 casts 3 m from it; 1 has no lure in reach.
  h.receive(2, lure_at(300), kChannelOwnership);
  h.run(250'000);
  CHECK(h.asks() == 0);  // held 300 ms first
  h.run(500'000);
  REQUIRE(h.asks() == 1);
  CHECK(messages_to<HandoverAsk>(h, 1)[0] == HandoverAsk{placed(7), 0, 2});
  CHECK(h.session.stats().fish_to_lure == 1);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
}

TEST_CASE("issue 151: the owner keeps a fish on its lure, or one the other lure is not clearly nearer") {
  auto asked = [](FishLure owners, FishLure others, bool fight = false) {
    OwnerHarness h;
    h.stand(1, 3);
    h.stand(2, 4);
    h.run(kSecond);
    if (fight) {  // the owner says it fights it: no fight lock for a fish
      ObjectPresent p = present_in("Field", {placed(7)});
      p.objects[0].flags = object_presence::awake | object_presence::in_fight;
      h.receive(1, p, kChannelOwnership);
    }
    h.receive(1, owners, kChannelOwnership);
    h.receive(2, others, kChannelOwnership);
    h.run(1'500'000);
    return h.asks() == 1;
  };
  CHECK_FALSE(asked(lure_at(50, fish_lure::hooked), lure_at(0, fish_lure::drawn)));  // hooked
  CHECK_FALSE(asked(lure_at(300), lure_at(250)));  // only 50 cm nearer
  CHECK(asked(lure_at(300), lure_at(150)));        // 1.5 m nearer
  CHECK(asked(lure_at(300), lure_at(350, fish_lure::drawn)));  // it swims at 2's lure
  // Review must-fix: 2's copy turns at a lure 3 m farther than 1's, which
  // the owner's fish circles before it bites: it stays (no ping-pong).
  CHECK_FALSE(asked(lure_at(100), lure_at(400, fish_lure::drawn)));
  // Only the owner's hooked counts: a late list from an old owner is distance.
  CHECK_FALSE(asked(lure_at(300), lure_at(250, fish_lure::hooked)));
  CHECK(asked(lure_at(300), lure_at(150, fish_lure::hooked)));
  CHECK_FALSE(asked(lure_at(100, fish_lure::drawn), lure_at(400, fish_lure::drawn)));
  CHECK(asked(lure_at(kFishLureNone), lure_at(550)));  // the owner has none in reach
  CHECK_FALSE(asked(lure_at(300), lure_at(kFishLureNone)));
  CHECK(asked(lure_at(300), lure_at(150), true));  // a fight lock does not hold a fish
}

TEST_CASE("issue 151: an old lure list counts as no lure") {
  SessionConfig config = quiet_config();
  config.fish_lure_cooldown_us = 3 * kSecond;
  OwnerHarness h(config);
  h.stand(1, 3);
  h.stand(2, 4);
  h.receive(2, lure_at(kFishLureNone), kChannelOwnership);
  h.run(3 * kSecond);
  // 1 owns it; 2 casts near it, then says nothing more for 3 s.
  h.receive(2, lure_at(100), kChannelOwnership);
  h.receive(1, lure_at(kFishLureNone), kChannelOwnership);
  h.run(750'000);
  REQUIRE(h.asks() == 1);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  // 2 owns it now. 1's lure is nearer, but its list is stale by the time
  // the 3 s cooldown is over: no ask.
  h.clear();
  h.receive(1, lure_at(50), kChannelOwnership);
  h.run(3'500'000);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  // Said again, fresh: asked.
  h.receive(1, lure_at(50), kChannelOwnership);
  h.run(750'000);
  CHECK(messages_to<HandoverAsk>(h, 2).size() == 1);
}

TEST_CASE("issue 151: a hooked fish waits for its owner: a late list, a pause") {
  auto other_takes = [](bool pause) {
    OwnerHarness h;
    h.stand(1, 3);
    h.stand(2, 4);
    h.run(kSecond);
    h.receive(1, lure_at(25, fish_lure::hooked), kChannelOwnership);
    if (pause) h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
    // 1 says nothing more for 8 s (a network stall, or the pause menu);
    // 2's lure is right beside the fish all the while.
    for (int i = 0; i < 16; ++i) {
      h.receive(2, lure_at(0, fish_lure::drawn), kChannelOwnership);
      h.run(500'000);
    }
    return h.asks() != 0;
  };
  CHECK_FALSE(other_takes(false));
  CHECK_FALSE(other_takes(true));

  // Not hooked: a paused owner's fish goes to the lure near it.
  OwnerHarness h;
  h.stand(1, 3);
  h.stand(2, 40);
  h.run(kSecond);
  h.receive(1, lure_at(300), kChannelOwnership);
  h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
  for (int i = 0; i < 14; ++i) {
    h.receive(2, lure_at(400), kChannelOwnership);
    h.run(500'000);
  }
  REQUIRE(h.asks() == 1);
  CHECK(messages_to<HandoverAsk>(h, 1)[0] == HandoverAsk{placed(7), 0, 2});
}

TEST_CASE("a gimmick event start goes to the others in the sender's scene only, never kept (deku-dungeon-2)") {
  ObjectHarness h;
  h.receive(1, sample_in("KokiriForest"), kChannelPlayerSamples);  // it came from there (the late one below)
  h.receive(1, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  h.receive(2, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  h.receive(3, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.clear();
  DungeonEvent e;
  e.player_number = 0;  // ours: the server writes the sender
  e.scene = "InsideTheDekuTree";
  e.name = "InsideTheDekuTree_Gimmick_RoomD_PlatformUp";
  h.receive(1, e, kChannelSession);
  const auto got = messages_to<DungeonEvent>(h, 2);
  REQUIRE(got.size() == 1);
  CHECK(got.front().player_number == 1);
  CHECK(got.front().name == e.name);
  CHECK(messages_to<DungeonEvent>(h, 1).empty());
  CHECK(messages_to<DungeonEvent>(h, 3).empty());
  // From the scene the sender left (late): dropped and counted.
  h.clear();
  e.scene = "KokiriForest";
  h.receive(1, e, kChannelSession);
  CHECK(messages_to<DungeonEvent>(h, 3).empty());
  CHECK(h.session.stats().scene_relay_late == 1);
  // Not kept: a player entering later (past scene_relay_late_us) gets nothing.
  h.clear();
  h.now += 1'500'000;
  h.receive(3, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  CHECK(messages_to<DungeonEvent>(h, 3).empty());
}

TEST_CASE("a door play goes to the others in the sender's scene only, never kept (design-door-open-seen-0142)") {
  ObjectHarness h;
  h.receive(1, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.receive(2, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.receive(3, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  h.clear();
  DoorPlay d;
  d.player_number = 0;  // ours: the server writes the sender
  d.placement = 0x508e2bd85d7a21eaull;
  d.command = 0x9c2d1f00u;
  h.receive(1, d, kChannelSession);
  const auto got = messages_to<DoorPlay>(h, 2);
  REQUIRE(got.size() == 1);
  CHECK(got.front().player_number == 1);
  CHECK(got.front().placement == d.placement);
  CHECK(got.front().command == d.command);
  CHECK(messages_to<DoorPlay>(h, 1).empty());
  CHECK(messages_to<DoorPlay>(h, 3).empty());
  // Not kept: a player entering later gets nothing.
  h.clear();
  h.receive(3, sample_in("KokiriForest"), kChannelPlayerSamples);
  CHECK(messages_to<DoorPlay>(h, 3).empty());
}

TEST_CASE("a story cutscene's end goes to the others in the sender's scene only, never kept (story-skip-together)") {
  ObjectHarness h;
  h.receive(1, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.receive(2, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.receive(3, sample_in("LostWoods"), kChannelPlayerSamples);
  h.clear();
  const StoryEnd e{0, flag_hash("KokiriForest_Meet_DekuTree_MeetDekuTree_01"), 0};  // ours: the server writes the sender
  h.receive(1, e, kChannelSession);
  const auto got = messages_to<StoryEnd>(h, 2);
  REQUIRE(got.size() == 1);
  CHECK(got.front().player_number == 1);
  CHECK(got.front().name == e.name);
  CHECK(messages_to<StoryEnd>(h, 1).empty());
  CHECK(messages_to<StoryEnd>(h, 3).empty());
  // Not kept: a player entering later gets nothing.
  h.clear();
  h.receive(3, sample_in("KokiriForest"), kChannelPlayerSamples);
  CHECK(messages_to<StoryEnd>(h, 3).empty());
}

TEST_CASE("a story start said again goes to the sender's scene, also to a game coming in within the second (0153)") {
  ObjectHarness h;
  h.join(4, "Darunia");
  h.receive(1, sample_in("SacredForestMeadow"), kChannelPlayerSamples);  // it came from there (the late one below)
  h.receive(1, sample_in("ForestTemple"), kChannelPlayerSamples);
  h.receive(2, sample_in("ForestTemple"), kChannelPlayerSamples);
  h.receive(3, sample_in("SacredForestMeadow"), kChannelPlayerSamples);
  h.receive(4, sample_in("SacredForestMeadow"), kChannelPlayerSamples);
  h.clear();
  StoryRuns r{0, "ForestTemple", "Dm_ForestTemple_0015", {0.0f, 100.0f, -3.5f}, story_runs::running};
  h.receive(1, r, kChannelSession);
  REQUIRE(messages_to<StoryRuns>(h, 2).size() == 1);
  CHECK(messages_to<StoryRuns>(h, 2).front().player_number == 1);
  CHECK(messages_to<StoryRuns>(h, 2).front().place == r.place);
  CHECK(messages_to<StoryRuns>(h, 1).empty());
  CHECK(messages_to<StoryRuns>(h, 3).empty());
  // Player 3 comes in half a second later: sent to it once; player 4 past the second: the next word.
  h.clear();
  h.now += 500'000;
  h.receive(3, sample_in("ForestTemple"), kChannelPlayerSamples);
  CHECK(messages_to<StoryRuns>(h, 3).size() == 1);
  CHECK(messages_to<StoryRuns>(h, 2).empty());
  h.clear();
  h.now += 1'500'000;
  h.receive(4, sample_in("ForestTemple"), kChannelPlayerSamples);
  CHECK(messages_to<StoryRuns>(h, 4).empty());
  h.receive(1, r, kChannelSession);
  CHECK(messages_to<StoryRuns>(h, 4).size() == 1);
  // Late, from the scene the sender left: withheld.
  h.clear();
  r.scene = "SacredForestMeadow";
  h.receive(1, r, kChannelSession);
  for (const ConnectionId id : {1, 2, 3, 4}) CHECK(messages_to<StoryRuns>(h, id).empty());
  CHECK(h.session.stats().scene_relay_late == 1);
}

TEST_CASE("a switch state goes to the others in the sender's scene only, never kept (room-objects)") {
  ObjectHarness h;
  h.receive(1, sample_in("KokiriForest"), kChannelPlayerSamples);  // it came from there (the late one below)
  h.receive(1, sample_in("DodongoCavern"), kChannelPlayerSamples);
  h.receive(2, sample_in("DodongoCavern"), kChannelPlayerSamples);
  h.receive(3, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.clear();
  SwitchState s;
  s.scene = "DodongoCavern";
  s.name = "Obj_StepSwitch_A_01";
  s.place = {17.2f, 112.3f, -23.0f};
  s.plug = 0x1234abcdu;
  s.on = true;
  h.receive(1, s, kChannelSession);
  const auto got = messages_to<SwitchState>(h, 2);
  REQUIRE(got.size() == 1);
  CHECK(got.front().player_number == 1);
  CHECK(got.front().on);
  CHECK(messages_to<SwitchState>(h, 1).empty());
  CHECK(messages_to<SwitchState>(h, 3).empty());
  h.clear();
  s.scene = "KokiriForest";  // late, from a scene the sender left
  h.receive(1, s, kChannelSession);
  CHECK(messages_to<SwitchState>(h, 3).empty());
  CHECK(h.session.stats().scene_relay_late == 1);
}

TEST_CASE("a platform clock goes to the others in the sender's scene only, never kept (platforms-b)") {
  ObjectHarness h;
  h.receive(1, sample_in("KokiriForest"), kChannelPlayerSamples);  // it came from there (the late one below)
  h.receive(1, sample_in("DodongoCavern"), kChannelPlayerSamples);
  h.receive(2, sample_in("DodongoCavern"), kChannelPlayerSamples);
  h.receive(3, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.clear();
  PlatformClock p;
  p.player_number = 0;  // ours: the server writes the sender
  p.scene = "DodongoCavern";
  p.server_time_us = 5'000'000;
  p.ticks.push_back({0x7f36b7404e6b5890ull, (std::uint64_t{4} << 32) | 0x30, 2.5f, 1.0f, 0.0f});
  h.receive(1, p, kChannelObjectSamples);
  const auto got = messages_to<PlatformClock>(h, 2);
  REQUIRE(got.size() == 1);
  CHECK(got.front().player_number == 1);
  CHECK(got.front().ticks == p.ticks);
  CHECK(got.front().server_time_us == p.server_time_us);
  CHECK(messages_to<PlatformClock>(h, 1).empty());
  CHECK(messages_to<PlatformClock>(h, 3).empty());
  h.clear();
  p.scene = "KokiriForest";  // the scene the sender left (late): dropped
  h.receive(1, p, kChannelObjectSamples);
  CHECK(messages_to<PlatformClock>(h, 3).empty());
  h.clear();
  h.receive(3, sample_in("DodongoCavern"), kChannelPlayerSamples);
  CHECK(messages_to<PlatformClock>(h, 3).empty());  // not kept
  // The pause counters (platforms-b2) go the same way.
  h.clear();
  PlatformCounter k;
  k.scene = "DodongoCavern";
  k.server_time_us = 6'000'000;
  k.ticks.push_back({0xabcdefull, 3'000'000, 500'000, 4});
  h.receive(2, k, kChannelObjectSamples);
  const auto counters = messages_to<PlatformCounter>(h, 3);
  REQUIRE(counters.size() == 1);
  CHECK(counters.front().player_number == 2);
  CHECK(counters.front().ticks == k.ticks);
  CHECK(messages_to<PlatformCounter>(h, 1).size() == 1);  // all three are in DodongoCavern now
  CHECK(messages_to<PlatformCounter>(h, 2).empty());      // not back to the sender
}

// fix-scene-relay-order-0143: a switch hit or gimmick started in a player's first or last second in a room reaches the
// others in that room.
TEST_CASE("fix-scene-relay-order-0143: a switch sent before the sender's first sample of a new scene is relayed there") {
  ObjectHarness h;
  h.join(4, "Mido");
  h.receive(1, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.receive(2, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.receive(3, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  h.receive(4, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  h.clear();
  // Player 1 went through the door: its SWITCH_STATE (reliable) came before its first PLAYER_SAMPLE there.
  SwitchState s;
  s.scene = "InsideTheDekuTree";
  s.name = "Obj_Switch_A_01";
  s.place = {17.2f, 112.3f, -23.0f};
  s.plug = 0x1234abcdu;
  s.on = true;
  h.receive(1, s, kChannelSession);
  CHECK(messages_to<SwitchState>(h, 3).size() == 1);
  CHECK(messages_to<SwitchState>(h, 4).size() == 1);
  CHECK(messages_to<SwitchState>(h, 2).empty());
  CHECK(messages_to<SwitchState>(h, 1).empty());
  // Its sample comes: nothing again. Then a late one from the forest it left is still late.
  h.clear();
  h.receive(1, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  CHECK(messages_to<SwitchState>(h, 3).empty());
  s.scene = "KokiriForest";
  h.receive(1, s, kChannelSession);
  CHECK(messages_to<SwitchState>(h, 2).empty());
  CHECK(h.session.stats().scene_relay_late == 1);
  // Back through the door: its own samples say so, and the forest is its scene again.
  h.clear();
  h.receive(1, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.receive(1, s, kChannelSession);
  CHECK(messages_to<SwitchState>(h, 2).size() == 1);
}

TEST_CASE("fix-scene-relay-order-0143: a switch held up past two scene loads never shuts out the scene its sender is in") {
  ObjectHarness h;
  h.receive(1, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.receive(2, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.receive(3, sample_in("LostWoods"), kChannelPlayerSamples);
  h.receive(1, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  h.receive(1, sample_in("LostWoods"), kChannelPlayerSamples);
  h.clear();
  // A reliable switch from the forest, two loads back, comes only now (resent after a lost packet).
  SwitchState s;
  s.scene = "KokiriForest";
  s.name = "Obj_Switch_A_01";
  s.place = {17.2f, 112.3f, -23.0f};
  s.plug = 0x1234abcdu;
  s.on = true;
  h.receive(1, s, kChannelSession);
  // The woods' switches still reach the woods, now and after the next sample.
  h.clear();
  s.scene = "LostWoods";
  h.receive(1, s, kChannelSession);
  CHECK(messages_to<SwitchState>(h, 3).size() == 1);
  h.clear();
  h.receive(1, sample_in("LostWoods"), kChannelPlayerSamples);
  h.receive(1, s, kChannelSession);
  CHECK(messages_to<SwitchState>(h, 3).size() == 1);
  // Its samples move it on: the woods are the scene it left, so a late one from there is dropped.
  h.receive(1, sample_in("SacredForestMeadow"), kChannelPlayerSamples);
  h.clear();
  const auto late = h.session.stats().scene_relay_late;
  h.receive(1, s, kChannelSession);
  CHECK(messages_to<SwitchState>(h, 3).empty());
  CHECK(h.session.stats().scene_relay_late == late + 1);
}

TEST_CASE("fix-scene-relay-order-0143: a switch that waited over the rate is relayed to the scene it was sent in") {
  ObjectHarness h;
  h.receive(1, sample_in("DodongoCavern"), kChannelPlayerSamples);
  h.receive(2, sample_in("DodongoCavern"), kChannelPlayerSamples);
  h.receive(3, sample_in("LostWoods"), kChannelPlayerSamples);
  h.clear();
  // Player 1 is over its reliable rate: what it sends now waits (rate_deferred).
  for (int i = 0; i < 130; ++i) h.receive(1, TestPayload{static_cast<std::uint32_t>(i), {}}, kChannelSession);
  SwitchState s;
  s.scene = "DodongoCavern";
  s.name = "Obj_StepSwitch_A_01";
  s.place = {17.2f, 112.3f, -23.0f};
  s.plug = 0x1234abcdu;
  s.on = true;
  h.receive(1, s, kChannelSession);
  CHECK(messages_to<SwitchState>(h, 2).empty());  // waiting
  // It leaves before its turn comes (samples never wait).
  h.receive(1, sample_in("LostWoods"), kChannelPlayerSamples);
  h.clear();
  for (int i = 0; i < 10; ++i) {
    h.now += 100'000;
    h.session.tick(h.now);
  }
  h.collect();
  const auto got = messages_to<SwitchState>(h, 2);
  REQUIRE(got.size() == 1);
  CHECK(got.front().player_number == 1);
  CHECK(messages_to<SwitchState>(h, 3).empty());
  CHECK(h.session.stats().scene_relay_late == 0);
}

TEST_CASE("fix-scene-relay-order-0143: a player who came into the scene within a second gets its switches and gimmicks once") {
  ObjectHarness h;
  h.join(4, "Mido");
  h.receive(1, sample_in("DodongoCavern"), kChannelPlayerSamples);
  h.receive(2, sample_in("DodongoCavern"), kChannelPlayerSamples);
  h.receive(3, sample_in("DeathMountainTrail"), kChannelPlayerSamples);
  h.receive(4, sample_in("DeathMountainTrail"), kChannelPlayerSamples);
  h.clear();
  SwitchState s;
  s.scene = "DodongoCavern";
  s.name = "Obj_StepSwitch_A_01";
  s.place = {17.2f, 112.3f, -23.0f};
  s.plug = 0x1234abcdu;
  s.on = true;
  h.receive(1, s, kChannelSession);
  DungeonEvent e;
  e.scene = "DodongoCavern";
  e.name = "DodongoCavern_Gimmick_RoomA_Door";
  h.receive(1, e, kChannelSession);
  CHECK(messages_to<SwitchState>(h, 2).size() == 1);
  CHECK(messages_to<SwitchState>(h, 3).empty());  // still loading the cavern
  // Player 3's game was loading the cavern: its first sample there comes half a second later.
  h.clear();
  h.now += 500'000;
  h.receive(3, sample_in("DodongoCavern"), kChannelPlayerSamples);
  REQUIRE(messages_to<SwitchState>(h, 3).size() == 1);
  CHECK(messages_to<SwitchState>(h, 3).front().player_number == 1);
  CHECK(messages_to<DungeonEvent>(h, 3).size() == 1);
  CHECK(messages_to<SwitchState>(h, 2).empty());  // it had it
  CHECK(messages_to<SwitchState>(h, 1).empty());  // never back to the sender
  CHECK(h.session.stats().scene_relay_replayed == 2);
  // Once only, even back out and in within the second.
  h.clear();
  h.receive(3, sample_in("DeathMountainTrail"), kChannelPlayerSamples);
  h.receive(3, sample_in("DodongoCavern"), kChannelPlayerSamples);
  CHECK(messages_to<SwitchState>(h, 3).empty());
  // Player 4 comes past the second: not kept.
  h.clear();
  h.now += 600'000;
  h.receive(4, sample_in("DodongoCavern"), kChannelPlayerSamples);
  CHECK(messages_to<SwitchState>(h, 4).empty());
  CHECK(messages_to<DungeonEvent>(h, 4).empty());
}

TEST_CASE("fix-scene-relay-order-0143: a host's save load forgets the kept switches") {
  ObjectHarness h;
  h.receive(1, sample_in("DodongoCavern"), kChannelPlayerSamples);
  h.receive(2, sample_in("DodongoCavern"), kChannelPlayerSamples);
  h.receive(3, sample_in("DeathMountainTrail"), kChannelPlayerSamples);
  h.clear();
  SwitchState s;
  s.scene = "DodongoCavern";
  s.name = "Obj_StepSwitch_A_01";
  s.place = {17.2f, 112.3f, -23.0f};
  s.plug = 0x1234abcdu;
  s.on = true;
  h.receive(2, s, kChannelSession);
  CHECK(messages_to<SwitchState>(h, 1).size() == 1);
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);  // the host loaded a save
  REQUIRE(h.session.stats().host_resets == 1);
  h.clear();
  h.now += 300'000;
  h.receive(3, sample_in("DodongoCavern"), kChannelPlayerSamples);
  CHECK(messages_to<SwitchState>(h, 3).empty());
  CHECK(h.session.stats().scene_relay_replayed == 0);
}

TEST_CASE("fix-scene-relay-order-0143: a player who came in gets the switch, its sender never its own") {
  ObjectHarness h;
  h.receive(1, sample_in("DodongoCavern"), kChannelPlayerSamples);
  SwitchState s;
  s.scene = "DodongoCavern";
  s.name = "Obj_StepSwitch_A_01";
  s.place = {17.2f, 112.3f, -23.0f};
  s.plug = 0x1234abcdu;
  s.on = true;
  h.clear();
  h.receive(1, s, kChannelSession);
  h.now += 300'000;
  h.receive(2, sample_in("DodongoCavern"), kChannelPlayerSamples);
  CHECK(messages_to<SwitchState>(h, 2).size() == 1);
  // The sender itself, back in after a trip out: never its own.
  h.clear();
  h.receive(1, sample_in("DeathMountainTrail"), kChannelPlayerSamples);
  h.receive(1, sample_in("DodongoCavern"), kChannelPlayerSamples);
  CHECK(messages_to<SwitchState>(h, 1).empty());
}

TEST_CASE("fix-scene-relay-order-0143: a flood of Link sounds and effects never holds back a FLAG_SET") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  const LinkSound sound{0, "SE_Link_Sword_Swing"};
  for (int i = 0; i < 300; ++i) h.receive(2, sound, channel_of(Message{sound}));
  // Their own budget: 120 at once (bursts of twice cosmetic_per_second), the rest dropped and counted, none waits.
  CHECK(messages_to<LinkSound>(h, 1).size() == 120);
  CHECK(h.session.stats().rate_limited == 180);
  CHECK(h.session.stats().rate_deferred == 0);
  h.clear();
  h.receive(2, FlagSet{0, {flag(5, 1)}}, kChannelProgress);
  const auto flags = messages_to<FlagSet>(h, 1);
  REQUIRE(flags.size() == 1);
  CHECK(flags.front() == FlagSet{2, {flag(5, 1)}});
  CHECK(h.session.stats().rate_deferred == 0);
  // The flags' own budget is whole: 119 more reliable messages go at once.
  h.clear();
  for (int i = 0; i < 119; ++i) h.receive(2, TestPayload{static_cast<std::uint32_t>(i), {}}, kChannelSession);
  CHECK(h.session.stats().rate_deferred == 0);
  // Emotes share the sounds' budget, which is spent: dropped, not waiting.
  h.receive(2, Emote{0, 5}, channel_of(Message{Emote{0, 5}}));
  CHECK(h.session.stats().rate_deferred == 0);
  CHECK(h.session.stats().rate_limited == 181);
}

TEST_CASE("ROGUE_WAVE: to the others in the sender's place with the sender's number, never kept") {
  Harness h;
  h.join(1, "Zelda");
  h.join(2, "Link");
  h.join(3, "Saria");
  h.receive(1, sample_in("Lost_Woods"), kChannelPlayerSamples);
  h.receive(2, sample_in("Lost_Woods"), kChannelPlayerSamples);
  h.receive(3, sample_in("Market"), kChannelPlayerSamples);
  h.clear();
  const RogueWave wave{0, kWaveFrost, 9, {1.0f, 2.0f, 3.0f}, {4.0f, 5.0f, 6.0f}, 77};
  h.receive(1, wave, channel_of(Message{wave}));
  RogueWave got = wave;
  got.player_number = 1;
  CHECK(messages_to<RogueWave>(h, 2) == std::vector<RogueWave>{got});
  CHECK(messages_to<RogueWave>(h, 1).empty());
  CHECK(messages_to<RogueWave>(h, 3).empty());
  h.clear();
  h.join(4, "Impa");
  CHECK(messages_to<RogueWave>(h, 4).empty());
}

namespace {

PlayerSample sample_at(const std::string& scene, Vec3 position) {
  PlayerSample s = sample_in(scene);
  s.position = position;
  return s;
}

VoiceFrame voice_frame(std::uint16_t sequence, std::uint8_t flags = 0) {
  VoiceFrame v;
  v.player_number = 0;  // ours: the server writes the sender
  v.sequence = sequence;
  v.flags = flags;
  if ((flags & voice::end) == 0) v.opus = {0xf8, 0x01, 0x02};
  return v;
}

}  // namespace

TEST_CASE("a voice frame goes to the players in the speaker's scene within the voice range (proximity-voip)") {
  ObjectHarness h;  // voice_range_m 35 by default
  h.receive(1, sample_at("KokiriForest", {0, 0, 0}), kChannelPlayerSamples);
  h.receive(2, sample_at("KokiriForest", {20, 0, 0}), kChannelPlayerSamples);
  h.receive(3, sample_at("KokiriForest", {0, 0, 50}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, voice_frame(7), kChannelVoice);
  const auto got = messages_to<VoiceFrame>(h, 2);
  REQUIRE(got.size() == 1);
  CHECK(got.front().player_number == 1);
  CHECK(got.front().sequence == 7);
  CHECK(got.front().opus == voice_frame(7).opus);
  CHECK(messages_to<VoiceFrame>(h, 1).empty());  // never back to the speaker
  CHECK(messages_to<VoiceFrame>(h, 3).empty());  // 50 m away
  CHECK(h.session.stats().voice_relayed == 1);
  CHECK(h.session.stats().voice_out_of_range == 1);
  // The end of a talk spurt reaches the whole scene.
  h.clear();
  h.receive(1, voice_frame(8, voice::end), kChannelVoice);
  CHECK(messages_to<VoiceFrame>(h, 2).size() == 1);
  CHECK(messages_to<VoiceFrame>(h, 3).size() == 1);
  // Another scene hears nothing, near or not.
  h.clear();
  h.receive(3, sample_at("Market", {0, 0, 0}), kChannelPlayerSamples);
  h.receive(1, voice_frame(9), kChannelVoice);
  CHECK(messages_to<VoiceFrame>(h, 3).empty());
  CHECK(messages_to<VoiceFrame>(h, 2).size() == 1);
}

TEST_CASE("a voice frame with no known place goes to the whole scene, and range 0 is the whole scene") {
  SessionConfig config;
  config.voice_range_m = 0.0f;
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, sample_at("KokiriForest", {0, 0, 0}), kChannelPlayerSamples);
  h.receive(2, sample_at("KokiriForest", {500, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, voice_frame(1), kChannelVoice);
  CHECK(messages_to<VoiceFrame>(h, 2).size() == 1);

  ObjectHarness r;
  r.receive(1, sample_at("KokiriForest", {0, 0, 0}), kChannelPlayerSamples);
  r.receive(2, sample_in("KokiriForest"), kChannelPlayerSamples);  // no position
  r.clear();
  r.receive(1, voice_frame(1), kChannelVoice);
  CHECK(messages_to<VoiceFrame>(r, 2).size() == 1);
  // A speaker whose scene is not known yet is not relayed at all.
  r.clear();
  r.receive(3, voice_frame(1), kChannelVoice);
  CHECK(messages_to<VoiceFrame>(r, 1).empty());
  CHECK(r.session.stats().voice_unplaced == 1);
}

TEST_CASE("one player hears at most voice_max_speakers voices at once") {
  SessionConfig config;
  config.voice_max_speakers = 2;
  Harness h(config);
  for (ConnectionId p = 1; p <= 4; ++p) {
    h.join(p, "P" + std::to_string(p));
    h.receive(p, sample_at("KokiriForest", {static_cast<float>(p), 0, 0}), kChannelPlayerSamples);
  }
  h.clear();
  h.receive(1, voice_frame(1), kChannelVoice);
  h.receive(2, voice_frame(1), kChannelVoice);
  h.receive(3, voice_frame(1), kChannelVoice);  // a third voice for player 4: left out
  auto heard = [&](ConnectionId to) {
    std::vector<std::uint8_t> from;
    for (const auto& v : messages_to<VoiceFrame>(h, to)) from.push_back(v.player_number);
    return from;
  };
  CHECK(heard(4) == std::vector<std::uint8_t>{1, 2});
  CHECK(h.session.stats().voice_capped >= 1);
  // Player 1 stops: its end goes out, and player 3 gets the place.
  h.clear();
  h.receive(1, voice_frame(2, voice::end), kChannelVoice);
  h.receive(3, voice_frame(2), kChannelVoice);
  CHECK(heard(4) == std::vector<std::uint8_t>{1, 3});
  // Player 2 goes quiet without an end (lost): after voice_quiet_us its place frees too.
  h.clear();
  h.now += 500'000;
  h.receive(3, sample_at("KokiriForest", {3, 0, 0}), kChannelPlayerSamples);
  h.receive(1, voice_frame(3), kChannelVoice);
  CHECK(heard(4) == std::vector<std::uint8_t>{1});
}

TEST_CASE("row 405: a player's stream and its objects each have their own budget, over the protocol's own need") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  PlayerSample sample;
  sample.time = {1, 1};
  PlayerPose pose;
  pose.time = {1, 1};
  pose.skeleton = 7;
  // The peak a 2-player game sends (session.hpp unreliable_per_second): per frame at 60 a second a PLAYER_SAMPLE,
  // and every other frame a pose send of 8 messages (body, 6 held pieces, Navi), plus 25 changing objects at 20 a
  // second, for 10 seconds. Before row 405 one budget of 240 a second held both channels and cut it.
  int objects = 0;
  for (int f = 0; f < 600; ++f) {
    h.now += 16'667;
    h.receive(1, sample, kChannelPlayerSamples);
    if (f % 2 == 0) {
      for (int m = 0; m < 8; ++m) h.receive(1, pose, kChannelPlayerSamples);
    }
    if (f % 3 == 0) {
      for (std::uint64_t o = 0; o < 25; ++o) {
        h.receive(1, ObjectSample{0, placed(100 + o), 0, state_at(1, 12)}, kChannelObjectSamples);
        ++objects;
      }
    }
  }
  CHECK(objects == 5000);
  CHECK(h.session.stats().rate_limited == 0);
  CHECK(rate_limited_text(h.session.stats()).empty());
  // An object flood uses up channel 4's budget only: the player's samples still all go.
  h.clear();
  h.now += 10'000'000;
  for (std::uint64_t o = 0; o < 5000; ++o) {
    h.receive(1, ObjectSample{0, placed(100 + o % 25), 0, state_at(1, 12)}, kChannelObjectSamples);
  }
  const auto limited = h.session.stats().rate_limited;
  CHECK(limited == 5000 - 2 * 1200);
  for (int i = 0; i < 60; ++i) {
    h.now += 16'667;
    h.receive(1, sample, kChannelPlayerSamples);
  }
  CHECK(h.session.stats().rate_limited == limited);
  std::size_t samples = 0;
  for (const Sent& sent : h.to(2)) samples += std::holds_alternative<PlayerSample>(sent.message) ? 1 : 0;
  CHECK(samples == 60);
  // What was dropped is said by player and type.
  CHECK(rate_limited_text(h.session.stats()) == "player 1 OBJECT_SAMPLE " + std::to_string(5000 - 2 * 1200));
}

TEST_CASE("row 405: rate_limited_text puts the biggest first, at most `most`, a type with no name by number") {
  Stats s;
  s.rate_limited_by[{1, static_cast<std::uint16_t>(MessageType::player_pose)}] = 40;
  s.rate_limited_by[{2, static_cast<std::uint16_t>(MessageType::object_sample)}] = 300;
  s.rate_limited_by[{1, 9999}] = 5;
  CHECK(rate_limited_text(s) == "player 2 OBJECT_SAMPLE 300, player 1 PLAYER_POSE 40, player 1 type 9999 5");
  CHECK(rate_limited_text(s, 1) == "player 2 OBJECT_SAMPLE 300");
  CHECK(rate_limited_text(Stats{}).empty());
}

TEST_CASE("voice frames have a budget of their own, apart from the samples'") {
  ObjectHarness h;
  h.receive(1, sample_at("KokiriForest", {0, 0, 0}), kChannelPlayerSamples);
  h.receive(2, sample_at("KokiriForest", {1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  const auto before = h.session.stats().rate_limited;
  // A burst of twice voice_per_second frames goes through at once; more is limited.
  for (std::uint16_t i = 0; i < 130; ++i) h.receive(1, voice_frame(i), kChannelVoice);
  CHECK(h.session.stats().rate_limited - before == 10);
  // The samples' budget is untouched.
  h.receive(1, sample_at("KokiriForest", {0, 0, 0}), kChannelPlayerSamples);
  CHECK(h.session.stats().rate_limited - before == 10);
}

// --- Encrypted traffic (docs/protocol.md "Encrypted traffic") ---

TEST_CASE("encrypted traffic: a right proof switches the connection to its keys first") {
  Harness h(with_password("hunter2"));
  h.connect(1);
  const Hello hello = hello_from("Link");
  h.session.received(1, kChannelSession, bytes_of(hello), h.now);
  // The challenge carries the server's key share.
  std::vector<Action> actions = h.session.take_actions();
  REQUIRE(actions.size() == 1);
  // A copy: `actions` is reassigned below.
  const SendAction challenge_send = std::get<SendAction>(actions[0]);
  Message decoded;
  REQUIRE(decode(challenge_send.bytes, decoded) == Error::none);
  const JoinChallenge challenge = std::get<JoinChallenge>(decoded);  // a copy: `decoded` is reused below
  REQUIRE(challenge.key_share.has_value());

  h.session.received(1, kChannelSession,
                     bytes_of(JoinProof{join_proof("hunter2", challenge.nonce, *hello.key_share, *challenge.key_share)}), h.now);
  actions = h.session.take_actions();
  REQUIRE(actions.size() >= 2);
  // The keys come before anything else, so WELCOME already goes sealed.
  const auto* encrypt = std::get_if<EncryptAction>(&actions[0]);
  REQUIRE(encrypt != nullptr);
  CHECK(encrypt->who == 1);
  REQUIRE(decode(std::get<SendAction>(actions[1]).bytes, decoded) == Error::none);
  CHECK(std::holds_alternative<Welcome>(decoded));

  // The game makes the same keys from what it sent and got.
  static const KeyPair game_keys = KeyPair::from_secret({7, 7, 7});
  const auto game = derive_traffic_keys(game_keys, *challenge.key_share, "hunter2",
                                        bytes_of(hello), challenge_send.bytes, false);
  REQUIRE(game.has_value());
  CHECK(game->send == encrypt->keys.receive);
  CHECK(game->receive == encrypt->keys.send);
  CHECK(game->send != game->receive);
}

TEST_CASE("encrypted traffic: a wrong proof gets no keys") {
  Harness h(with_password("hunter2"));
  const JoinNonce nonce = challenge_for(h, 1, "Link");
  h.clear();
  h.receive(1, JoinProof{h.proof("hunter3", nonce)}, kChannelSession);
  CHECK(h.encrypted.empty());
  const auto refused = only_message_to<Refused>(h, 1);
  REQUIRE(refused);
  CHECK(refused->reason == RefuseReason::bad_password);
}

TEST_CASE("encrypted traffic: a HELLO without a key share is refused before the challenge") {
  Harness h(with_password("hunter2"));
  h.connect(1);
  h.clear();
  Hello hello = hello_from("Link");
  hello.key_share.reset();  // an older game, or someone took it out on the way
  h.receive(1, hello, kChannelSession);
  CHECK_FALSE(only_message_to<JoinChallenge>(h, 1).has_value());
  const auto refused = only_message_to<Refused>(h, 1);
  REQUIRE(refused);
  CHECK(refused->reason == RefuseReason::wrong_protocol_version);
  CHECK(h.session.stats().no_key_share == 1);
  CHECK(h.session.player_count() == 0);
}

TEST_CASE("encrypted traffic: a session without a join password lets nobody in") {
  // coop_server does not start without one; the session refuses as well.
  Session open{SessionConfig{}};
  REQUIRE(open.connected(1, 0, std::nullopt));
  open.take_actions();
  open.received(1, kChannelSession, bytes_of(hello_from("Link")), 0);
  bool refused = false;
  for (const Action& a : open.take_actions()) {
    CHECK_FALSE(std::holds_alternative<EncryptAction>(a));
    if (const auto* send = std::get_if<SendAction>(&a)) {
      Message m;
      REQUIRE(decode(send->bytes, m) == Error::none);
      CHECK_FALSE(std::holds_alternative<Welcome>(m));
      CHECK_FALSE(std::holds_alternative<JoinChallenge>(m));
      if (const auto* r = std::get_if<Refused>(&m)) refused = r->reason == RefuseReason::bad_password;
    }
  }
  CHECK(refused);
  CHECK(open.player_count() == 0);
}

TEST_CASE("encrypted traffic: every join is keyed, and a HELLO without a key share is refused") {
  Harness h;  // the default test password, answered by the harness
  h.join(1, "Link");
  CHECK(h.encrypted == std::vector<ConnectionId>{1});
  Hello plain = hello_from("Zelda");
  plain.key_share.reset();  // an older game, or someone took it out on the way
  h.connect(2);
  h.clear();
  h.receive(2, plain, kChannelSession);
  CHECK(messages_to<Welcome>(h, 2).empty());
  const auto refused = only_message_to<Refused>(h, 2);
  REQUIRE(refused);
  CHECK(refused->reason == RefuseReason::wrong_protocol_version);
  CHECK(h.session.stats().no_key_share == 1);
  CHECK(h.encrypted == std::vector<ConnectionId>{1});
  CHECK(h.session.player_count() == 1);
}

TEST_CASE("encrypted traffic: a proof for other key shares (a relay in the middle) is refused") {
  Harness h(with_password("hunter2"));
  const JoinNonce nonce = challenge_for(h, 1, "Link");
  h.clear();
  // Right password and nonce, but made for the share someone in the middle
  // put in place of the game's: the server took the game's.
  const KeyPair middle = KeyPair::from_secret({9, 9, 9});
  h.receive(1, JoinProof{join_proof("hunter2", nonce, middle.share(), h.server_shares.at(nonce))},
            kChannelSession);
  CHECK(h.encrypted.empty());
  const auto refused = only_message_to<Refused>(h, 1);
  REQUIRE(refused);
  CHECK(refused->reason == RefuseReason::bad_password);
  CHECK(h.session.player_count() == 0);
  // And the old unbound proof is not taken either.
  const JoinNonce again = challenge_for(h, 2, "Zelda");
  h.clear();
  h.receive(2, JoinProof{join_proof("hunter2", again)}, kChannelSession);
  CHECK(only_message_to<Refused>(h, 2)->reason == RefuseReason::bad_password);
}

// 16 players (protocol 11): the cap, and who gets which stream
// (docs/protocol.md "Who gets which stream").
namespace {

PlayerSample sample_at(const std::string& scene, float x) {
  PlayerSample s;
  s.time = {1, 1};
  s.scene = scene;
  s.position = Vec3{x, 0.0f, 0.0f};
  return s;
}

PlayerPose a_pose() {
  PlayerPose p;
  p.skeleton = 7;
  PoseBone b;
  b.bone = 3;
  b.rotation = std::uint32_t{0xDFF7FDFFu};
  p.bones.push_back(b);
  return p;
}

template <typename T>
std::size_t count_to(const Harness& h, ConnectionId id) {
  std::size_t n = 0;
  for (const auto& m : h.to(id)) n += std::holds_alternative<T>(m.message) ? 1 : 0;
  return n;
}

}  // namespace

TEST_CASE("16 players: all take numbers 1 to 16, the 17th is told the server is full") {
  // 16 by default, now that the games' side takes 16 too (sixteen-hook-b).
  CHECK(SessionConfig{}.max_players == 16);
  SessionConfig sixteen;
  sixteen.max_players = 16;
  Harness h(sixteen);
  for (ConnectionId id = 1; id <= 16; ++id) h.join(id, "p" + std::to_string(id));
  CHECK(h.session.player_count() == 16);
  h.clear();
  h.connect(17);
  h.receive(17, hello_from("p17"), kChannelSession);
  const auto refused = only_message_to<Refused>(h, 17);
  REQUIRE(refused.has_value());
  CHECK(refused->reason == RefuseReason::server_full);
  CHECK(h.session.player_count() == 16);
}

TEST_CASE("16 players: the 16th's WELCOME lists the 15 others") {
  SessionConfig sixteen;
  sixteen.max_players = 16;
  Harness h(sixteen);
  for (ConnectionId id = 1; id <= 15; ++id) h.join(id, "p" + std::to_string(id));
  h.clear();
  h.join(16, "p16");
  std::optional<Welcome> w;
  for (const auto& m : h.to(16)) {
    if (const auto* got = std::get_if<Welcome>(&m.message)) w = *got;
  }
  REQUIRE(w.has_value());
  CHECK(w->player_number == 16);
  CHECK(w->players.size() == 15);
}

TEST_CASE("max_players (coop_server --max-players) caps the session below the default") {
  SessionConfig two;
  two.max_players = 2;
  Harness h(two);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.connect(3);
  h.receive(3, hello_from("Saria"), kChannelSession);
  const auto refused = only_message_to<Refused>(h, 3);
  REQUIRE(refused.has_value());
  CHECK(refused->reason == RefuseReason::server_full);
}

TEST_CASE("interest: poses go to the same scene only, every one near, every 3rd far") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Near");
  h.join(3, "Far");
  h.join(4, "Elsewhere");
  h.receive(1, sample_at("Field", 0.0f), kChannelPlayerSamples);
  h.receive(2, sample_at("Field", 500.0f), kChannelPlayerSamples);
  h.receive(3, sample_at("Field", 9000.0f), kChannelPlayerSamples);
  h.receive(4, sample_at("Village", 0.0f), kChannelPlayerSamples);
  h.clear();
  const std::uint8_t channel = channel_of(Message{a_pose()});
  for (int i = 0; i < 30; ++i) {
    h.now += 33'000;
    h.receive(1, a_pose(), channel);
  }
  CHECK(count_to<PlayerPose>(h, 2) == 30);
  CHECK(count_to<PlayerPose>(h, 3) == 10);
  CHECK(count_to<PlayerPose>(h, 4) == 0);
  CHECK(h.session.stats().interest_skipped == 20 + 30);
}

TEST_CASE("interest: samples go everywhere, every 6th to another scene") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Here");
  h.join(3, "Elsewhere");
  h.receive(2, sample_at("Field", 100.0f), kChannelPlayerSamples);
  h.receive(3, sample_at("Village", 0.0f), kChannelPlayerSamples);
  h.clear();
  for (int i = 0; i < 60; ++i) {
    h.now += 16'000;
    h.receive(1, sample_at("Field", 0.0f), kChannelPlayerSamples);
  }
  CHECK(count_to<PlayerSample>(h, 2) == 60);
  CHECK(count_to<PlayerSample>(h, 3) == 10);
}

TEST_CASE("interest: the pose upload cap holds poses back, shared by the players") {
  SessionConfig capped;
  capped.pose_upload_bytes_per_second = 600;  // two receivers: 300 B/s each
  Harness h(capped);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  const std::uint8_t channel = channel_of(Message{a_pose()});
  std::vector<std::uint8_t> bytes;
  REQUIRE(encode(Message{a_pose()}, bytes) == Error::none);
  for (int i = 0; i < 60; ++i) {  // 2 s at 30 a second
    h.now += 33'333;
    h.receive(1, a_pose(), channel);
  }
  // About 300 B/s for 2 s each, plus the first one.
  const std::size_t most = 600 / bytes.size() + 2;
  REQUIRE(most < 60);  // the cap has to bite for this test to mean anything
  CHECK(count_to<PlayerPose>(h, 2) <= most);
  CHECK(count_to<PlayerPose>(h, 2) >= most / 2);
  CHECK(count_to<PlayerPose>(h, 3) == count_to<PlayerPose>(h, 2));
  CHECK(h.session.stats().upload_capped > 0);
}

// --- The Lobby (docs/protocol.md "Lobby") ---

namespace {

template <typename T>
std::vector<T> all_to(const Harness& h, ConnectionId id) {
  std::vector<T> out;
  for (const Sent& s : h.to(id)) {
    if (const auto* m = std::get_if<T>(&s.message)) out.push_back(*m);
  }
  return out;
}

bool was_dropped(const Harness& h, ConnectionId id) {
  return std::find(h.dropped.begin(), h.dropped.end(), id) != h.dropped.end();
}

}  // namespace

// Split screen: extra local players on one connection (docs/protocol.md, "Local players").
namespace {

LocalJoined local_joined_to(const Harness& h, ConnectionId id) {
  const auto answers = messages_of<LocalJoined>(h, id);
  REQUIRE(answers.size() == 1);
  return answers[0];
}

bool nothing_to_local_players(const Harness& h) {
  return std::none_of(h.sent.begin(), h.sent.end(), [](const Sent& s) { return s.to >= kLocalPlayerIds; }) &&
         std::none_of(h.dropped.begin(), h.dropped.end(), [](ConnectionId id) { return id >= kLocalPlayerIds; });
}

}  // namespace

TEST_CASE("lobby: only the host may kick, ban or mute, others are told no") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  for (const LobbyActionKind a : {LobbyActionKind::kick, LobbyActionKind::ban,
                                  LobbyActionKind::mute_voice, LobbyActionKind::mute_chat}) {
    h.receive(2, LobbyAction{a, 3}, kChannelSession);
    CHECK(only_message_to<LobbyResult>(h, 2) == LobbyResult{a, 3, LobbyResultCode::not_host});
    CHECK(h.to(3).empty());
    CHECK(h.to(1).empty());
    CHECK(h.dropped.empty());
    h.clear();
  }
  CHECK(h.session.stats().lobby_refused == 4);
  CHECK(h.session.stats().lobby_done == 0);
  CHECK(h.session.player_count() == 3);
  // The host cannot do it to itself, nor to nobody.
  h.receive(1, LobbyAction{LobbyActionKind::kick, 1}, kChannelSession);
  CHECK(only_message_to<LobbyResult>(h, 1) ==
        LobbyResult{LobbyActionKind::kick, 1, LobbyResultCode::is_host});
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::kick, 9}, kChannelSession);
  CHECK(only_message_to<LobbyResult>(h, 1) ==
        LobbyResult{LobbyActionKind::kick, 9, LobbyResultCode::no_player});
  CHECK(h.session.player_count() == 3);
}

TEST_CASE("lobby: a kicked player is told, closed, reported as kicked, and may join again") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::kick, 2}, kChannelSession);
  // fix-owner-online-kick-rejoin-loop-0152: told who took it out (a server line), then REFUSED, in that order.
  {
    const auto msgs = h.to(2);
    REQUIRE(msgs.size() == 2);
    const auto* said = std::get_if<Chat>(&msgs[0].message);
    REQUIRE(said != nullptr);
    CHECK(said->player_number == kPlayerSelf);
    CHECK(said->text.rfind("you were kicked by ", 0) == 0);
    const auto* refused = std::get_if<Refused>(&msgs[1].message);
    REQUIRE(refused != nullptr);
    CHECK(*refused == Refused{RefuseReason::kicked});
  }
  CHECK(was_dropped(h, 2));
  CHECK(all_to<PlayerLeft>(h, 3) == std::vector<PlayerLeft>{PlayerLeft{2, LeaveReason::kicked}});
  CHECK(all_to<LobbyResult>(h, 1) ==
        std::vector<LobbyResult>{LobbyResult{LobbyActionKind::kick, 2, LobbyResultCode::done}});
  CHECK(h.session.player_count() == 2);
  // The transport's close afterwards changes nothing, whatever it says.
  h.clear();
  h.session.disconnected(2, h.now, {}, /*drop=*/true);
  h.collect();
  CHECK(h.to(3).empty());
  // A kick is not a ban: the same name comes back.
  h.join(4, "Zelda");
  CHECK(h.session.player_count() == 3);
}

TEST_CASE("lobby: a banned player's name and address are refused until the session ends") {
  Harness h;
  constexpr std::uint32_t kHome = 0x0A00A8C0;  // 192.168.0.10 in ENet's memory order
  constexpr std::uint32_t kOther = 0x0B00A8C0;
  h.join(1, "Link");
  h.join(2, "Zelda", kHome);
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  {   // (fix-owner-online-kick-rejoin-loop-0152: who banned it, then REFUSED)
    const auto msgs = h.to(2);
    REQUIRE(msgs.size() == 2);
    const auto* said = std::get_if<Chat>(&msgs[0].message);
    REQUIRE(said != nullptr);
    CHECK(said->text.rfind("you were banned by ", 0) == 0);
    const auto* refused = std::get_if<Refused>(&msgs[1].message);
    REQUIRE(refused != nullptr);
    CHECK(*refused == Refused{RefuseReason::banned});
  }
  CHECK(was_dropped(h, 2));
  CHECK(h.session.player_count() == 1);
  // The same name from elsewhere, any case: refused.
  h.clear();
  h.connect(3, kOther);
  h.receive(3, hello_from("ZELDA"), kChannelSession);
  CHECK(all_to<Refused>(h, 3) == std::vector<Refused>{Refused{RefuseReason::banned}});
  // Another name from the same address: refused.
  h.clear();
  h.connect(4, kHome);
  h.receive(4, hello_from("Impa"), kChannelSession);
  CHECK(all_to<Refused>(h, 4) == std::vector<Refused>{Refused{RefuseReason::banned}});
  CHECK(h.session.stats().lobby_banned == 2);
  // Someone else from elsewhere: in.
  h.join(5, "Saria", kOther);
  CHECK(h.session.player_count() == 2);
  // Everyone leaves: a new session forgets the ban.
  h.session.disconnected(1, h.now);
  h.session.disconnected(5, h.now);
  h.collect();
  h.join(6, "Zelda", kHome);
  CHECK(h.session.player_count() == 1);
}

TEST_CASE("lobby: a ban never takes this PC's own address (relayed players share it)") {
  Harness h;
  constexpr std::uint32_t kLoopback = 0x0100007F;  // 127.0.0.1 in ENet's memory order
  h.join(1, "Link", kLoopback);
  h.join(2, "Zelda", kLoopback);
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  CHECK(h.session.player_count() == 1);
  h.join(3, "Saria", kLoopback);  // another relayed player
  CHECK(h.session.player_count() == 2);
}

TEST_CASE("lobby: a player muted in chat is not relayed, everyone is told, unmute") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::mute_chat, 2}, kChannelSession);
  const LobbyMutes muted{2, lobby_mute::chat};
  CHECK(all_to<LobbyMutes>(h, 1) == std::vector<LobbyMutes>{muted});
  CHECK(all_to<LobbyMutes>(h, 2) == std::vector<LobbyMutes>{muted});
  CHECK(all_to<LobbyMutes>(h, 3) == std::vector<LobbyMutes>{muted});
  h.clear();
  h.receive(2, Chat{0, "spam"}, kChannelSession);
  CHECK(h.to(1).empty());
  CHECK(h.to(3).empty());
  CHECK(h.session.stats().chat_muted == 1);
  // Muting twice changes nothing.
  h.receive(1, LobbyAction{LobbyActionKind::mute_chat, 2}, kChannelSession);
  CHECK(only_message_to<LobbyResult>(h, 1) ==
        LobbyResult{LobbyActionKind::mute_chat, 2, LobbyResultCode::unchanged});
  // The others still talk.
  h.clear();
  h.receive(3, Chat{0, "hi"}, kChannelSession);
  CHECK(all_to<Chat>(h, 1) == std::vector<Chat>{Chat{3, "hi"}});
  // Back on.
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::unmute_chat, 2}, kChannelSession);
  CHECK(all_to<LobbyMutes>(h, 3) == std::vector<LobbyMutes>{LobbyMutes{2, 0}});
  h.clear();
  h.receive(2, Chat{0, "sorry"}, kChannelSession);
  CHECK(all_to<Chat>(h, 1) == std::vector<Chat>{Chat{2, "sorry"}});
}

TEST_CASE("lobby: a muted player stays muted after leaving and coming back, joiners are told") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, LobbyAction{LobbyActionKind::mute_voice, 2}, kChannelSession);
  h.session.disconnected(2, h.now);
  h.collect();
  h.clear();
  const Welcome w = h.join(3, "zelda");
  const LobbyMutes muted{w.player_number, lobby_mute::voice};
  CHECK(all_to<LobbyMutes>(h, 3) == std::vector<LobbyMutes>{muted});
  CHECK(all_to<LobbyMutes>(h, 1) == std::vector<LobbyMutes>{muted});
  h.clear();
  h.join(4, "Saria");  // a newcomer learns who is muted
  CHECK(all_to<LobbyMutes>(h, 4) == std::vector<LobbyMutes>{muted});
}

TEST_CASE("a new name goes to everyone, a refused one only back to its sender, and a mute goes along") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.receive(1, LobbyAction{LobbyActionKind::mute_chat, 2}, kChannelSession);
  h.clear();
  h.receive(2, PlayerName{0, "Sheik"}, kChannelSession);
  const std::vector<PlayerName> now{PlayerName{2, "Sheik"}};
  CHECK(all_to<PlayerName>(h, 1) == now);
  CHECK(all_to<PlayerName>(h, 2) == now);
  CHECK(all_to<PlayerName>(h, 3) == now);
  // Another player's name, and a blank one: the sender alone hears the name it keeps.
  for (const char* bad : {"link", "   "}) {
    h.clear();
    h.receive(2, PlayerName{0, bad}, kChannelSession);
    CHECK(all_to<PlayerName>(h, 2) == now);
    CHECK(h.to(1).empty());
    CHECK(h.to(3).empty());
  }
  // The player has no key, so the Lobby knows it by name: still muted under the new one.
  h.clear();
  h.receive(2, Chat{0, "hi"}, kChannelSession);
  CHECK(h.to(1).empty());
  // A player who joins later gets the new name.
  const Welcome w = h.join(4, "Impa");
  CHECK(std::count_if(w.players.begin(), w.players.end(),
                      [](const PlayerInfo& p) { return p.number == 2 && p.nickname == "Sheik"; }) == 1);
}

TEST_CASE("lobby: a player muted in voice is not relayed, the others are") {
  ObjectHarness h;
  h.receive(1, sample_at("KokiriForest", {0, 0, 0}), kChannelPlayerSamples);
  h.receive(2, sample_at("KokiriForest", {1, 0, 0}), kChannelPlayerSamples);
  h.receive(3, sample_at("KokiriForest", {2, 0, 0}), kChannelPlayerSamples);
  h.receive(1, LobbyAction{LobbyActionKind::mute_voice, 2}, kChannelSession);
  h.clear();
  h.receive(2, voice_frame(1), kChannelVoice);
  CHECK(count_to<VoiceFrame>(h, 1) == 0);
  CHECK(count_to<VoiceFrame>(h, 3) == 0);
  CHECK(h.session.stats().voice_muted == 1);
  h.receive(3, voice_frame(1), kChannelVoice);
  CHECK(count_to<VoiceFrame>(h, 1) == 1);
  CHECK(count_to<VoiceFrame>(h, 2) == 1);
  h.receive(1, LobbyAction{LobbyActionKind::unmute_voice, 2}, kChannelSession);
  h.clear();
  h.receive(2, voice_frame(2), kChannelVoice);
  CHECK(count_to<VoiceFrame>(h, 1) == 1);
}

TEST_CASE("the host passes in join order: to the player in the longest, not the lowest number") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.session.disconnected(2, h.now);   // (number 2 is free again)
  h.join(4, "Mido");                  // joins last, takes number 2
  h.collect();
  h.clear();
  h.session.disconnected(1, h.now);   // the host leaves
  h.collect();
  CHECK(h.session.host() == 3);       // Saria (number 3, in longer), not Mido (number 2)
  h.session.disconnected(3, h.now);
  h.collect();
  CHECK(h.session.host() == 2);       // (Mido: number 2)
}

TEST_CASE("lobby: when the host leaves, the new host has the controls and the mutes hold") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.receive(1, LobbyAction{LobbyActionKind::mute_chat, 3}, kChannelSession);
  h.session.disconnected(1, h.now);
  h.collect();
  REQUIRE(h.session.host() == 2);
  h.clear();
  h.receive(3, Chat{0, "still muted"}, kChannelSession);
  CHECK(h.to(2).empty());
  h.receive(3, LobbyAction{LobbyActionKind::kick, 2}, kChannelSession);
  CHECK(only_message_to<LobbyResult>(h, 3) ==
        LobbyResult{LobbyActionKind::kick, 2, LobbyResultCode::not_host});
  h.clear();
  h.receive(2, LobbyAction{LobbyActionKind::kick, 3}, kChannelSession);
  CHECK(all_to<Refused>(h, 3) == std::vector<Refused>{Refused{RefuseReason::kicked}});
  CHECK(h.session.player_count() == 1);
}

TEST_CASE("local players: a seat gets its own number, the others meet it, its own game is told only LOCAL_JOINED") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(1, LocalJoin{1, "Saria"}, kChannelSession);
  const LocalJoined answer = local_joined_to(h, 1);
  CHECK(answer == LocalJoined{1, 3, RefuseReason::server_full});
  CHECK(messages_of<PlayerJoined>(h, 1).empty());
  CHECK(messages_of<PlayerJoined>(h, 2) == std::vector<PlayerJoined>{{3, "Saria"}});
  CHECK(h.session.player_count() == 3);
  CHECK(h.session.stats().local_joined == 1);
  // Asked again: the same answer, nobody told twice.
  h.clear();
  h.receive(1, LocalJoin{1, "Saria"}, kChannelSession);
  CHECK(local_joined_to(h, 1).player_number == 3);
  CHECK(h.to(2).empty());
  // A later joiner finds it in its WELCOME.
  const Welcome w = h.join(4, "Darunia");
  CHECK(std::find(w.players.begin(), w.players.end(), PlayerInfo{3, "Saria"}) != w.players.end());
  CHECK(nothing_to_local_players(h));
}

TEST_CASE("local players: with max_guest_seats a guest's game adds that many seats, the host's game more") {
  SessionConfig config;
  config.max_guest_seats = 1;   // (a public game's: HostServiceConfig::kPublicGuestSeats)
  Harness h(config);
  h.join(1, "Link");   // the host
  h.join(2, "Zelda");
  h.clear();
  h.receive(2, LocalJoin{1, "Saria"}, kChannelSession);
  CHECK(local_joined_to(h, 2).player_number != 0);
  h.clear();
  h.receive(2, LocalJoin{2, "Mido"}, kChannelSession);
  CHECK(local_joined_to(h, 2) == LocalJoined{2, 0, RefuseReason::server_full});
  CHECK(messages_of<PlayerJoined>(h, 1).empty());
  h.receive(1, LocalJoin{1, "Malon"}, kChannelSession);
  h.receive(1, LocalJoin{2, "Talon"}, kChannelSession);
  CHECK(h.session.player_count() == 5);
}

TEST_CASE("local players: what its game sends in the envelope reaches the others as the local player's") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, LocalJoin{2, "Saria"}, kChannelSession);
  h.clear();
  PlayerSample sample;
  sample.time = {9, 1};
  sample.position = Vec3{4.0f, 5.0f, 6.0f};
  h.receive(1, *local_envelope(2, sample), kChannelPlayerSamples);
  h.receive(1, *local_envelope(2, PlayerStatus{0, status::paused}), kChannelSession);
  CHECK(h.to(1).empty());  // never back to its own game
  const auto msgs = h.to(2);
  REQUIRE(msgs.size() == 2);
  CHECK(msgs[0].channel == kChannelPlayerSamples);
  const auto* s = std::get_if<PlayerSample>(&msgs[0].message);
  REQUIRE(s != nullptr);
  CHECK(s->player_number == 3);
  CHECK(s->position == sample.position);
  CHECK(std::get<PlayerStatus>(msgs[1].message) == PlayerStatus{3, status::paused});
  // A seat nobody joined: dropped and counted.
  h.clear();
  h.receive(1, *local_envelope(1, sample), kChannelPlayerSamples);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().local_no_seat == 1);
  // The others' messages go to the game, never to the local player itself.
  h.clear();
  h.receive(2, Chat{0, "hi"}, kChannelSession);
  CHECK(messages_of<Chat>(h, 1) == std::vector<Chat>{{2, "hi"}});
  CHECK(nothing_to_local_players(h));
}

TEST_CASE("local players: refused as bad name, name taken or server full") {
  SessionConfig three;
  three.max_players = 3;
  Harness h(three);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(1, LocalJoin{1, "  "}, kChannelSession);
  CHECK(local_joined_to(h, 1) == LocalJoined{1, 0, RefuseReason::bad_name});
  h.clear();
  h.receive(1, LocalJoin{1, "Zelda"}, kChannelSession);
  CHECK(local_joined_to(h, 1) == LocalJoined{1, 0, RefuseReason::name_taken});
  h.clear();
  h.receive(1, LocalJoin{1, "Saria"}, kChannelSession);
  CHECK(local_joined_to(h, 1).player_number == 3);
  h.clear();
  h.receive(2, LocalJoin{1, "Mido"}, kChannelSession);
  CHECK(local_joined_to(h, 2) == LocalJoined{1, 0, RefuseReason::server_full});
  CHECK(messages_of<PlayerJoined>(h, 1).empty());
  CHECK(h.session.stats().local_refused == 3);
  // And a game's HELLO with the local player's name is refused, never taken over.
  h.clear();
  SessionConfig open;
  Harness g(open);
  g.join(1, "Link");
  g.receive(1, LocalJoin{1, "Saria"}, kChannelSession);
  g.clear();
  g.connect(2);
  g.receive(2, hello_from("Saria"), kChannelSession);
  const auto refused = messages_of<Refused>(g, 2);
  REQUIRE(refused.size() == 1);
  CHECK(refused[0].reason == RefuseReason::name_taken);
  CHECK(nothing_to_local_players(g));
}

TEST_CASE("local players: LOCAL_LEAVE frees the number, the others are told, its game is not") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, LocalJoin{3, "Saria"}, kChannelSession);
  h.clear();
  h.receive(1, LocalLeave{3}, kChannelSession);
  CHECK(messages_of<PlayerLeft>(h, 2) == std::vector<PlayerLeft>{{3, LeaveReason::left}});
  CHECK(messages_of<PlayerLeft>(h, 1).empty());
  CHECK(h.session.player_count() == 2);
  h.clear();
  CHECK(h.join(5, "Mido").player_number == 3);  // the number is free again
  // A leave for a seat nobody has: nothing.
  h.clear();
  h.receive(1, LocalLeave{1}, kChannelSession);
  CHECK(h.sent.empty());
}

TEST_CASE("local players: they live by their game's traffic, leave with it, and never host") {
  Harness h;
  h.join(1, "Link");     // hosts
  h.join(2, "Zelda");
  h.receive(1, LocalJoin{1, "Saria"}, kChannelSession);
  h.receive(2, LocalJoin{1, "Mido"}, kChannelSession);
  h.clear();
  // 12 s: both games keep talking; nobody is dropped.
  for (int i = 0; i < 48; ++i) {
    h.now += 250'000;
    h.receive(1, Ping{h.now}, kChannelSession);
    h.receive(2, Ping{h.now}, kChannelSession);
    h.session.tick(h.now);
    h.collect();
  }
  CHECK(h.dropped.empty());
  CHECK(h.session.player_count() == 4);
  CHECK(nothing_to_local_players(h));
  // The host's game goes: its local player goes first, then it; the lowest
  // remaining real player (2) hosts, not local player 3.
  h.clear();
  h.session.disconnected(1, h.now);
  h.collect();
  const auto left = messages_of<PlayerLeft>(h, 2);
  REQUIRE(left.size() == 2);
  CHECK(left[0].player_number == 3);
  CHECK(left[1].player_number == 1);
  const auto hosts = messages_of<Host>(h, 2);
  REQUIRE(hosts.size() == 1);
  CHECK(hosts[0].player_number == 2);
  CHECK(h.session.player_count() == 2);
  CHECK(nothing_to_local_players(h));
}

TEST_CASE("local players: a split-screen game that goes silent times out with its seats, and the server lives") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, LocalJoin{1, "Saria"}, kChannelSession);
  h.receive(1, LocalJoin{2, "Mido"}, kChannelSession);
  h.clear();
  // Game 1 (and so its seats) goes quiet; game 2 keeps talking past the silence timeout.
  for (int i = 0; i < 48; ++i) {
    h.now += 250'000;
    h.receive(2, Ping{h.now}, kChannelSession);
    h.session.tick(h.now);
    h.collect();
  }
  CHECK(h.dropped == std::vector<ConnectionId>{1});
  CHECK(h.session.player_count() == 1);
  const auto left = messages_of<PlayerLeft>(h, 2);
  REQUIRE(left.size() == 3);
  CHECK(left[2].player_number == 1);
  CHECK(nothing_to_local_players(h));
}

// design-trial-seats-0145 S3: a split-screen seat goes down and is revived across PCs.
TEST_CASE("trial seats S3: a revive of a seat reaches its game's connection, never from its own game") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, LocalJoin{1, "Saria"}, kChannelSession);
  const std::uint8_t seat = local_joined_to(h, 1).player_number;
  REQUIRE(seat != 0);
  h.clear();
  h.receive(2, DbnoRevive{0, seat, true}, kChannelOwnership);   // player 2 beside game 1's seat
  CHECK(only_message_to<DbnoRevive>(h, 1) == DbnoRevive{2, seat, true});   // the target kept: game 1 knows whose
  CHECK(h.to(2).empty());
  CHECK(nothing_to_local_players(h));
  CHECK(h.session.stats().dbno_revives_relayed == 1);
  h.clear();
  h.receive(1, DbnoRevive{0, seat, true}, kChannelOwnership);   // player 1 on its own seat: never a message
  const auto own_seat = local_envelope(1, DbnoRevive{0, 1, true});   // the seat on its own player 1
  REQUIRE(own_seat.has_value());
  h.receive(1, *own_seat, kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().dbno_revives_dropped == 2);
  // The seat holds B beside player 2 (another PC): DBNO_REVIVE in its envelope, sent as the seat's own.
  const auto on_other = local_envelope(1, DbnoRevive{0, 2, true});
  REQUIRE(on_other.has_value());
  h.receive(1, *on_other, kChannelSession);
  CHECK(only_message_to<DbnoRevive>(h, 2) == DbnoRevive{seat, 2, true});
  CHECK(h.to(1).empty());
  CHECK(nothing_to_local_players(h));
}

TEST_CASE("trial seats S3: a seat's DBNO_STATE is relayed as the seat's, never back to its own game") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, LocalJoin{1, "Saria"}, kChannelSession);
  const std::uint8_t seat = local_joined_to(h, 1).player_number;
  REQUIRE(seat != 0);
  h.clear();
  const auto down = local_envelope(1, DbnoStatus{0, DbnoState::downed, 450, 0, 0, 50});
  REQUIRE(down.has_value());
  h.receive(1, *down, kChannelSession);
  CHECK(only_message_to<DbnoStatus>(h, 2) == DbnoStatus{seat, DbnoState::downed, 450, 0, 0, 50});
  CHECK(h.to(1).empty());
  CHECK(nothing_to_local_players(h));
}

TEST_CASE("local players: seats' envelopes do not use up their game's own message rate") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, LocalJoin{1, "Saria"}, kChannelSession);
  h.clear();
  PlayerSample sample;
  sample.time = {1, 1};
  sample.position = Vec3{1.0f, 0.0f, 0.0f};
  // (row 405: past a burst of twice unreliable_per_second, 1200)
  for (int i = 0; i < 1500; ++i) h.receive(1, *local_envelope(1, sample), kChannelPlayerSamples);
  CHECK(h.session.stats().rate_limited > 0);  // the seat is held to its own rate
  h.clear();
  sample.time = {2, 1};
  h.receive(1, sample, kChannelPlayerSamples);  // the game's own player still gets through
  const auto got = messages_of<PlayerSample>(h, 2);
  REQUIRE(got.size() == 1);
  CHECK(got[0].player_number == 1);
}

// --- The Lobby: by the player key (HELLO, protocol 11), not the name ---

namespace {

PlayerKey key_of(std::uint8_t n) {
  PlayerKey k{};
  k.fill(n);
  return k;
}

// Connects and sends a HELLO with this player key; returns the REFUSED, if any.
std::optional<Refused> join_keyed(Harness& h, ConnectionId id, const std::string& name, std::uint8_t key,
                                  std::optional<std::uint32_t> address = std::nullopt) {
  h.connect(id, address);
  h.player_keys[id] = key_of(key);
  h.receive(id, hello_from(name), kChannelSession);
  const auto refused = all_to<Refused>(h, id);
  if (!refused.empty()) return refused.front();
  REQUIRE_FALSE(all_to<Welcome>(h, id).empty());
  return std::nullopt;
}

}  // namespace

TEST_CASE("a report offer goes to the others once a minute, never from a muted player, never to a late joiner") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  const ReportOffer offer{0, {1, 2, 3}};
  h.receive(2, offer, kChannelSession);
  CHECK(h.to(2).empty());
  for (ConnectionId id : {1u, 3u}) {
    const auto got = all_to<ReportOffer>(h, id);
    REQUIRE(got.size() == 1);
    CHECK(got[0] == ReportOffer{2, {1, 2, 3}});
  }
  h.clear();
  h.receive(2, offer, kChannelSession);  // too soon
  CHECK(all_to<ReportOffer>(h, 1).empty());
  CHECK(h.session.stats().report_offers_dropped == 1);
  h.receive(3, offer, kChannelSession);  // another player's is its own
  CHECK(all_to<ReportOffer>(h, 1).size() == 1);
  h.clear();
  h.now += kReportOfferApartUs;
  h.receive(2, offer, kChannelSession);
  CHECK(all_to<ReportOffer>(h, 1).size() == 1);
  h.clear();
  h.join(4, "Sam");
  CHECK(all_to<ReportOffer>(h, 4).empty());
  // The host muted their chat: nothing of theirs is said there.
  h.receive(1, LobbyAction{LobbyActionKind::mute_chat, 3}, kChannelSession);
  h.clear();
  h.now += kReportOfferApartUs;
  h.receive(3, offer, kChannelSession);
  CHECK(all_to<ReportOffer>(h, 1).empty());
  CHECK(h.session.stats().report_offers_dropped == 2);
}

TEST_CASE("lobby: a muted player who comes back under another name, with the same key, is still muted") {
  Harness h;
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2));
  h.receive(1, LobbyAction{LobbyActionKind::mute_chat, 2}, kChannelSession);
  h.session.disconnected(2, h.now);
  h.collect();
  h.clear();
  REQUIRE_FALSE(join_keyed(h, 3, "NotZelda", 2));
  h.clear();
  h.receive(3, Chat{0, "new name"}, kChannelSession);
  CHECK(h.to(1).empty());
  CHECK(h.session.stats().chat_muted == 1);
  // Someone else who takes the muted name, with their own key: not muted.
  h.session.disconnected(3, h.now);
  h.collect();
  REQUIRE_FALSE(join_keyed(h, 4, "Zelda", 9));
  h.clear();
  h.receive(4, Chat{0, "hi"}, kChannelSession);
  CHECK(all_to<Chat>(h, 1).size() == 1);
}

TEST_CASE("lobby: a ban follows the key: a new name does not get in, others behind the same router do") {
  Harness h;
  constexpr std::uint32_t kHome = 0x0A00A8C0;  // 192.168.0.10 in ENet's memory order
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2, kHome));
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  CHECK(h.session.player_count() == 1);
  h.clear();
  CHECK(join_keyed(h, 3, "Sheik", 2, kHome) == Refused{RefuseReason::banned});  // renamed: still out
  h.clear();
  CHECK_FALSE(join_keyed(h, 4, "Impa", 4, kHome));  // a housemate, own key: in (no address ban)
  h.clear();
  CHECK_FALSE(join_keyed(h, 5, "Zelda", 5));        // another player called Zelda: in
  CHECK(h.session.stats().lobby_banned == 1);
}

TEST_CASE("lobby: a host's kept bans are in force from the start and stay when the session empties") {
  auto list = std::make_shared<BanList>();
  const auto ids = HostIdentity::fresh();   // (the host's id: an old game's key is kept as hk for it)
  {
    SessionConfig config;
    config.host_identity = ids;
    config.ban_list = list;
    config.ask_new_players = false;   // (old games are asked about after a ban: Phase 2's own cases; here the key alone)
    Harness h(config);
    REQUIRE_FALSE(join_keyed(h, 1, "Link", 1, 0x0100007F));   // (the host's own game: 127.0.0.1, no tag; no PC id known)
    REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2));
    CHECK(list->bans() == 0);
    h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
    REQUIRE(list->bans() == 1);
    CHECK(list->text().find("k?:") != std::string::npos);   // (an old game's key: hashed, never raw)
    CHECK(list->text().find(id_hex(key_of(2))) == std::string::npos);
  }
  SessionConfig config;
  config.host_identity = ids;
  config.ban_list = list;
  config.ask_new_players = false;
  Harness h(config);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  h.clear();
  CHECK(join_keyed(h, 2, "Sheik", 2) == Refused{RefuseReason::banned});   // (the key: out under any name)
  h.clear();
  CHECK_FALSE(join_keyed(h, 3, "Zelda", 3));                            // (another Zelda: in)
  // Everyone leaves (the session empties): the kept ban stays.
  h.session.disconnected(1, h.now);
  h.session.disconnected(3, h.now);
  h.clear();
  REQUIRE_FALSE(join_keyed(h, 4, "Link", 1));
  h.clear();
  CHECK(join_keyed(h, 5, "Sheik", 2) == Refused{RefuseReason::banned});
}

namespace {

// design-perma-ban-0144: the host's id, its kept list, a day; the host's own PC is `own_pc` (0: not known).
struct IdHost {
  std::shared_ptr<const HostIdentity> ids = HostIdentity::fresh();
  std::shared_ptr<BanList> list = std::make_shared<BanList>();
  std::vector<std::string> logs;
};

PcHardened pc_of(std::uint8_t n) {
  PcHardened p{};
  p.fill(n);
  return p;
}

SessionConfig id_config(IdHost& host, std::uint8_t own_pc = 9) {
  SessionConfig c;
  c.host_identity = host.ids;
  c.ban_list = host.list;
  if (own_pc != 0) c.own_pc = {pc_part_for_host(pc_of(own_pc), host.ids->public_key())};
  c.today = [] { return *day_of("2026-12-17"); };
  c.log = [&host](const std::string& line) { host.logs.push_back(line); };
  return c;
}

// A new game: player id `player`, on PC `pc` (0: none readable), with an old raw key or none. Refused, or not (in, or
// held: the test looks).
std::optional<Refused> join_id(Harness& h, ConnectionId id, const std::string& name, std::uint8_t player, std::uint8_t pc,
                               std::optional<std::uint32_t> address = std::nullopt,
                               std::optional<std::uint8_t> old_key = std::nullopt,
                               std::optional<std::uint16_t> port = std::nullopt) {
  Harness::GameId g;
  g.secret.fill(player);
  if (pc != 0) g.pcs.push_back(pc_of(pc));
  if (old_key) g.old_key = key_of(*old_key);
  h.game_ids[id] = g;
  h.connect(id, address, port);
  h.receive(id, hello_from(name), kChannelSession);
  const auto refused = all_to<Refused>(h, id);
  if (!refused.empty()) return refused.front();
  return std::nullopt;
}

bool welcomed(const Harness& h, ConnectionId id) { return !all_to<Welcome>(h, id).empty(); }
bool held_for_host(const Harness& h, ConnectionId id) { return !all_to<JoinKnock>(h, id).empty(); }

constexpr std::uint32_t kOwnLoop = 0x0100007F;   // 127.0.0.1 in ENet's memory order

}  // namespace

TEST_CASE("perma ban: a kept ban holds over a new name, key and kit on the same PC, and its new ids are linked") {
  IdHost host;
  Harness h(id_config(host));
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  REQUIRE_FALSE(join_id(h, 2, "Zelda", 2, 3));
  CHECK(h.session.stats().players_proved == 2);
  CHECK(h.player_keys.empty());   // (no raw key went out: the HOST_ID checked)
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  REQUIRE(host.list->bans() == 1);
  h.clear();
  CHECK(join_id(h, 3, "Sheik", 5, 3) == Refused{RefuseReason::banned});   // a fresh kit, a new name, the same PC
  CHECK(join_id(h, 4, "Impa", 5, 4) == Refused{RefuseReason::banned});    // that kit's id on another PC: still out
  CHECK_FALSE(join_id(h, 5, "Saria", 6, 7));   // someone else: in once the host lets them in (Phase 2: new to the host)
  REQUIRE(held_for_host(h, 5));
  h.receive(1, JoinAllow{all_to<JoinKnock>(h, 1).back().knock, true, false}, kChannelSession);
  CHECK(welcomed(h, 5));
  // The host was told once (per ban and day), with names only.
  const auto told = all_to<Chat>(h, 1);
  CHECK(std::count_if(told.begin(), told.end(),
                      [](const Chat& c) { return c.text.find("was turned away: ") != std::string::npos; }) == 1);
  CHECK(std::count_if(told.begin(), told.end(), [](const Chat& c) {
          return c.text == "Sheik was turned away: same PC as Zelda, banned 12-17";
        }) == 1);
  // The session empties and the host hosts again: still out.
  h.session.disconnected(1, h.now);
  h.session.disconnected(5, h.now);
  h.clear();
  REQUIRE_FALSE(join_id(h, 6, "Link", 1, 9, kOwnLoop));
  h.clear();
  CHECK(join_id(h, 7, "Zelda", 2, 3) == Refused{RefuseReason::banned});
  CHECK(h.session.stats().lobby_banned == 3);
}

TEST_CASE("perma ban: the host's own PC is never written down, and a stranger cannot come into an empty window first") {
  IdHost host;
  Harness h(id_config(host));
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  REQUIRE_FALSE(join_id(h, 2, "Navi", 2, 9, kOwnLoop));   // a second game on the host's PC
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  REQUIRE(host.list->bans() == 1);
  CHECK(host.list->text().find("pc:") == std::string::npos);   // (only its player id: the PC is the host's)
  h.clear();
  CHECK_FALSE(join_id(h, 3, "Tatl", 3, 9, kOwnLoop));   // another game on the host's PC: in
  CHECK(welcomed(h, 3));
  h.clear();
  CHECK(join_id(h, 4, "Navi", 2, 5) == Refused{RefuseReason::banned});   // that player id elsewhere: out
  h.session.disconnected(1, h.now);
  h.session.disconnected(3, h.now);
  h.clear();
  CHECK(join_id(h, 5, "Stranger", 7, 6) == Refused{RefuseReason::not_let_in});
  CHECK(h.session.stats().host_not_in == 1);
  h.clear();
  CHECK_FALSE(join_id(h, 6, "Link", 1, 9, kOwnLoop));
  CHECK(welcomed(h, 6));
}

TEST_CASE("perma ban: a network alone asks the host in a private game (a let-in joins), refuses in a public one") {
  constexpr std::uint32_t kHouse = 0x0A00A8C0;
  IdHost host;
  {
    Harness h(id_config(host));
    REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
    REQUIRE_FALSE(join_id(h, 2, "Zelda", 2, 3, kHouse));
    h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
    h.clear();
    CHECK_FALSE(join_id(h, 3, "Sister", 4, 5, kHouse));
    CHECK(held_for_host(h, 3));
    CHECK(h.session.stats().bans_asked == 1);
    const auto chats = all_to<Chat>(h, 1);
    REQUIRE_FALSE(chats.empty());
    CHECK(chats.back().text.find("on the same network as Zelda, banned 12-17") != std::string::npos);
    const auto knocks = all_to<JoinKnock>(h, 1);
    REQUIRE_FALSE(knocks.empty());
    h.receive(1, JoinAllow{knocks.back().knock, true, false}, kChannelSession);
    CHECK(welcomed(h, 3));
    CHECK(host.list->text().find("+p:") == std::string::npos);   // (a network-only match links nothing)
  }
  SessionConfig config = id_config(host);
  config.public_game = true;
  Harness h(config);
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  h.clear();
  CHECK(join_id(h, 2, "Sister", 4, 5, kHouse) == Refused{RefuseReason::banned});
}

TEST_CASE("perma ban: an old game banned now keeps out old games with that key, a new game proving it is only asked") {
  IdHost host;
  Harness h(id_config(host));
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  REQUIRE_FALSE(join_keyed(h, 2, "Fake", 7));   // an old game (no PLAYER_ID) showing raw key 7: a framer's copy?
  CHECK(h.session.stats().players_proved == 1);
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  REQUIRE(host.list->text().find("k?:") != std::string::npos);
  h.clear();
  CHECK(join_keyed(h, 3, "Fake2", 7) == Refused{RefuseReason::banned});
  h.clear();
  // The real owner of key 7, on a new game: asked, never refused, nothing linked.
  CHECK_FALSE(join_id(h, 4, "Real", 4, 5, std::nullopt, 7));
  CHECK(held_for_host(h, 4));
  CHECK(host.list->text().find("+p:") == std::string::npos);
}

TEST_CASE("perma ban: an earlier ban by key (coop-bans.txt) holds for the updated game by its key's proof, and links it") {
  IdHost host;
  host.list->add_old_ban(id_hex(old_key_hk(host.ids->public_key(), key_of(7))), *day_of("2026-12-01"));
  Harness h(id_config(host));
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  h.clear();
  CHECK(join_id(h, 2, "Zelda", 2, 3, std::nullopt, 7) == Refused{RefuseReason::banned});
  h.clear();
  CHECK(join_id(h, 3, "Zelda2", 8, 3) == Refused{RefuseReason::banned});   // its PC was linked
  h.clear();
  CHECK(join_keyed(h, 4, "Old", 7) == Refused{RefuseReason::banned});      // an old game with that key
  h.clear();
  CHECK_FALSE(join_id(h, 5, "Saria", 5, 5, std::nullopt, 6));              // another old key: in
}

TEST_CASE("perma ban: a PLAYER_ID copied from another connection does not open, and nothing is proved by it") {
  IdHost host;
  Harness h(id_config(host));
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  REQUIRE_FALSE(join_id(h, 2, "Zelda", 2, 3));
  REQUIRE(h.player_id_sent.count(2) == 1);
  h.player_id_override[3] = h.player_id_sent.at(2);
  h.player_keys[3] = key_of(3);
  h.connect(3);
  h.receive(3, hello_from("Copy"), kChannelSession);
  CHECK(h.session.stats().player_id_bad == 1);
  CHECK(h.session.stats().players_proved == 2);
  // A second PLAYER_ID on one connection, or one after the proof: dropped.
  h.receive_raw(2, h.player_id_sent.at(2), kChannelSession);
  CHECK(h.session.stats().player_id_stray == 1);   // (after the proof: never relayed)
}

TEST_CASE("perma ban: a Steam account the host's helper named is kept, and found under a new player id and PC") {
  IdHost host;
  Harness h(id_config(host));
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  h.session.set_steam_member(40001, 0x0110000100000042ull);
  REQUIRE_FALSE(join_id(h, 2, "Zelda", 2, 3, kOwnLoop, std::nullopt, 40001));
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  REQUIRE(host.list->text().find(" m:") != std::string::npos);
  h.session.disconnected(2, h.now);
  h.clear();
  CHECK(join_id(h, 3, "Sheik", 5, 6, kOwnLoop, std::nullopt, 40001) == Refused{RefuseReason::banned});
}

TEST_CASE("perma ban: /bans and /unban N in the console and the host's chat, no id in any log line") {
  IdHost host;
  Harness h(id_config(host));
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  REQUIRE_FALSE(join_id(h, 2, "Zelda", 2, 3, 0x0A00A8C0, 4));
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  h.run(5'000'000);   // (past the join's message rate: the line is not held back)
  h.clear();
  h.receive(1, Chat{0, "/bans"}, kChannelSession);
  const auto said = all_to<Chat>(h, 1);
  REQUIRE(said.size() == 2);   // (a line each: the count, then each ban)
  CHECK(said[0].text == "bans: 1 kept (/unban N lifts one)");
  CHECK(said[1].text.rfind("1 ban 2026-12-17 Zelda", 0) == 0);
  CHECK(all_to<Chat>(h, 2).empty());   // (never relayed)
  CHECK(join_id(h, 3, "Zelda", 2, 3) == Refused{RefuseReason::banned});
  h.run(5'000'000);
  h.clear();
  h.receive(1, Chat{0, "/unban 1"}, kChannelSession);
  CHECK(all_to<Chat>(h, 1).back().text == "unban: done");
  CHECK(h.session.admin("/bans", h.now) == "bans: none kept");
  h.run(5'000'000);
  h.clear();
  h.receive(1, Chat{0, "/unban Zelda"}, kChannelSession);   // (a name, not a number: told how, never thrown on)
  REQUIRE_FALSE(all_to<Chat>(h, 1).empty());
  CHECK(all_to<Chat>(h, 1).back().text == "bans: /bans lists them, /unban N lifts one");
  h.clear();
  CHECK_FALSE(join_id(h, 4, "Zelda", 2, 3));
  // No player id, PC part, key, hk, Steam or network hash, or address in any log line.
  std::vector<std::string> secrets{id_hex(key_of(4)), id_hex(old_key_hk(host.ids->public_key(), key_of(4))),
                                   "192.168", "10.0.168"};
  for (std::uint8_t p : {1, 2}) {
    IdSeed s{};
    s.fill(p);
    secrets.push_back(id_hex(player_tag(id_public_key(player_seed_for_host(s, host.ids->public_key())))).substr(0, 12));
  }
  for (std::uint8_t pc : {3, 9}) secrets.push_back(id_hex(pc_part_for_host(pc_of(pc), host.ids->public_key())).substr(0, 12));
  REQUIRE_FALSE(host.logs.empty());
  for (const std::string& line : host.logs) {
    for (const std::string& s : secrets) {
      CHECK_MESSAGE(line.find(s) == std::string::npos, line);
    }
  }
}

namespace {

// The player id a game with secret `player` proves to this host (the list's and coop-known.txt's "p:").
std::string p_of(const IdHost& host, std::uint8_t player) {
  IdSeed s{};
  s.fill(player);
  return id_hex(player_tag(id_public_key(player_seed_for_host(s, host.ids->public_key()))));
}

// An old game (no PLAYER_ID) with raw key `key`: held, refused or in (the test looks).
std::optional<Refused> join_old(Harness& h, ConnectionId id, const std::string& name, std::uint8_t key) {
  h.connect(id);
  h.player_keys[id] = key_of(key);
  h.receive(id, hello_from(name), kChannelSession);
  const auto refused = all_to<Refused>(h, id);
  if (!refused.empty()) return refused.front();
  return std::nullopt;
}

}  // namespace

TEST_CASE("perma ban P2: after a ban a player the host knows joins at once, a stranger waits and the host is told why") {
  IdHost host;
  // coop-known.txt kept since 12-01: Friend (player 4) played 10 minutes with this host on 12-10.
  auto known = std::make_shared<KnownPlayers>(KnownPlayers::fresh(*day_of("2026-12-01")));
  for (std::uint32_t i = 0; i < kKnownMinutes; ++i) known->add_minute(p_of(host, 4), "Friend", *day_of("2026-12-10"));
  SessionConfig config = id_config(host);
  config.known_players = known;
  config.silence_timeout_us = 60'000'000;
  Harness h(config);
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  REQUIRE_FALSE(join_id(h, 2, "Zelda", 2, 3));   // (no ban yet: nobody is asked about)
  CHECK(welcomed(h, 2));
  CHECK(h.session.stats().new_players_asked == 0);
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  REQUIRE(host.list->bans() == 1);
  h.clear();
  CHECK_FALSE(join_id(h, 3, "Friend", 4, 5));   // known: in at once, on a new PC too
  CHECK(welcomed(h, 3));
  CHECK(h.session.stats().joins_known == 1);
  h.run(5'000'000);   // (past the join's message rate: the host's line is not held back)
  h.clear();
  CHECK_FALSE(join_id(h, 4, "Stranger", 6, 7));
  REQUIRE(held_for_host(h, 4));
  CHECK(h.session.stats().new_players_asked == 1);
  CHECK((all_to<JoinKnock>(h, 4).back().flags & join_knock::new_player) != 0);   // (its line says why it waits)
  const auto knocks = all_to<JoinKnock>(h, 1);
  REQUIRE_FALSE(knocks.empty());
  CHECK((knocks.back().flags & join_knock::new_player) != 0);
  const auto chats = all_to<Chat>(h, 1);
  REQUIRE_FALSE(chats.empty());
  CHECK(chats.back().text == "Stranger asks to join: new to you (after a ban, players you have not played 10 min with wait). /allow or /deny");
  // (the list is older than a week: no "friends from before" words)
  // Let in always: known from now on (kept in coop-known.txt), past this hosting.
  h.receive(1, JoinAllow{knocks.back().knock, true, true}, kChannelSession);
  CHECK(welcomed(h, 4));
  CHECK(known->known(p_of(host, 6)));
  // Turned away always: a kept ban, as /ban.
  h.run(5'000'000);
  h.clear();
  CHECK_FALSE(join_id(h, 5, "Pest", 7, 8));
  REQUIRE(held_for_host(h, 5));
  h.receive(1, JoinAllow{all_to<JoinKnock>(h, 1).back().knock, false, true}, kChannelSession);
  CHECK(host.list->bans() == 2);
  h.clear();
  CHECK(join_id(h, 6, "Pest2", 9, 8) == Refused{RefuseReason::banned});   // (its PC)
}

TEST_CASE("perma ban P2: a flood of strangers after a ban tells the host only about the knocks that wait") {
  IdHost host;
  SessionConfig config = id_config(host);
  config.max_held_joins = 2;
  config.silence_timeout_us = 60'000'000;
  Harness h(config);
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  REQUIRE_FALSE(join_id(h, 2, "Zelda", 2, 3));
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  REQUIRE(host.list->bans() == 1);
  std::size_t full = 0;
  for (std::uint8_t i = 0; i < 20; ++i) {
    h.run(5'000'000);   // (past the message rate: every line the host is sent arrives)
    const auto r = join_id(h, 10 + i, "Knock" + std::to_string(i), static_cast<std::uint8_t>(20 + i),
                           static_cast<std::uint8_t>(60 + i), 0x0A000001u + i);
    if (r) ++full;   // (full while two wait; turned away once those knocks are over)
  }
  CHECK(full == 18);
  CHECK(h.session.stats().joins_held == 2);
  std::size_t told = 0;
  for (const Chat& chat : all_to<Chat>(h, 1)) told += chat.text.find(" asks to join: ") != std::string::npos ? 1 : 0;
  CHECK(told == 2);
}

TEST_CASE("perma ban P2: the first days after the update the question says why friends are asked, an old game is held") {
  IdHost host;
  SessionConfig config = id_config(host);   // (no coop-known.txt yet: a fresh one, since today)
  Harness h(config);
  REQUIRE(h.session.known_players().since() == *day_of("2026-12-17"));
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  REQUIRE_FALSE(join_id(h, 2, "Zelda", 2, 3));
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  h.clear();
  CHECK_FALSE(join_id(h, 3, "OldFriend", 4, 5));
  REQUIRE(held_for_host(h, 3));
  CHECK(all_to<Chat>(h, 1).back().text.find("; friends from before 12-17 are asked once. /allow or /deny") !=
        std::string::npos);
  h.run(5'000'000);   // (past the join's message rate)
  h.clear();
  CHECK_FALSE(join_old(h, 4, "Old", 8));   // an older game: never known (its key can be copied)
  REQUIRE(held_for_host(h, 4));
  CHECK(h.session.stats().old_games_asked == 1);
  CHECK(all_to<Chat>(h, 1).back().text.find("their game cannot prove who they are (an older version)") !=
        std::string::npos);
  CHECK((all_to<JoinKnock>(h, 4).back().flags & join_knock::new_player) != 0);
  // A second game on the host's own PC is never asked about.
  h.clear();
  CHECK_FALSE(join_id(h, 5, "Navi", 5, 9, kOwnLoop));
  CHECK(welcomed(h, 5));
}

TEST_CASE("perma ban P2: minutes played make a player known, a kick ends it, the row off asks nobody") {
  IdHost host;
  SessionConfig config = id_config(host);
  config.known_minute_us = 500'000;   // (a "minute" of half a second)
  Harness h(config);
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  REQUIRE_FALSE(join_id(h, 2, "Zelda", 2, 3));
  REQUIRE_FALSE(join_id(h, 3, "Navi", 5, 9, kOwnLoop));   // (the host's own PC: never counted)
  for (int i = 0; i < 14; ++i) {   // (all of them walk: a minute counts only for a player who did something in it)
    for (const ConnectionId id : {1u, 2u, 3u}) {
      PlayerSample walk;
      walk.time = {h.now, static_cast<std::uint32_t>(i + 1)};
      walk.position = Vec3{2.0f * static_cast<float>(i), 0.0f, 0.0f};
      h.receive(id, walk, kChannelPlayerSamples);
    }
    h.run(500'000);
  }
  CHECK(h.session.known_players().known(p_of(host, 2)));
  CHECK_FALSE(h.session.known_players().known(p_of(host, 1)));
  CHECK_FALSE(h.session.known_players().known(p_of(host, 5)));
  CHECK(h.session.known_players().text().find("| Zelda | p:" + p_of(host, 2)) != std::string::npos);
  h.receive(1, LobbyAction{LobbyActionKind::kick, all_to<Welcome>(h, 2).front().player_number}, kChannelSession);
  CHECK_FALSE(h.session.known_players().known(p_of(host, 2)));
  // The host's "Ask about new players after a ban" off: a stranger joins at once after a ban.
  IdHost other;
  SessionConfig off = id_config(other);
  off.ask_new_players = false;
  Harness h2(off);
  REQUIRE_FALSE(join_id(h2, 1, "Link", 1, 9, kOwnLoop));
  REQUIRE_FALSE(join_id(h2, 2, "Zelda", 2, 3));
  h2.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  h2.clear();
  CHECK_FALSE(join_id(h2, 3, "Stranger", 6, 7));
  CHECK(welcomed(h2, 3));
}

TEST_CASE("perma ban P2: a busy host is reminded once, no answer turns the player away with a clear reason") {
  IdHost host;
  SessionConfig config = id_config(host);
  config.approve_wait_us = 20'000'000;
  config.silence_timeout_us = 60'000'000;
  Harness h(config);
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  REQUIRE_FALSE(join_id(h, 2, "Zelda", 2, 3));
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  h.clear();
  CHECK_FALSE(join_id(h, 3, "Stranger", 6, 7));
  REQUIRE(held_for_host(h, 3));
  h.clear();
  h.run(11'000'000);
  const auto chats = all_to<Chat>(h, 1);
  CHECK(std::count_if(chats.begin(), chats.end(), [](const Chat& c) {
          return c.text.rfind("Stranger still waits to join (", 0) == 0;
        }) == 1);
  h.run(10'000'000);
  CHECK(all_to<Refused>(h, 3) == std::vector<Refused>{Refused{RefuseReason::not_let_in}});
  CHECK(h.session.stats().joins_unanswered == 1);
}

TEST_CASE("perma ban P2: the official game's newcomers door: off lets in regulars only, auto closes after 2 bans") {
  IdHost host;
  auto known = std::make_shared<KnownPlayers>(KnownPlayers::fresh(*day_of("2026-12-01")));
  for (std::uint32_t i = 0; i < kRegularMinutes; ++i) known->add_minute(p_of(host, 1), "Regular", *day_of("2026-12-16"));
  for (std::uint32_t i = 0; i < kRegularMinutes; ++i) known->add_minute(p_of(host, 2), "Today", *day_of("2026-12-17"));
  SessionConfig config = id_config(host, 0);
  config.dedicated = true;
  config.known_players = known;
  Harness h(config);
  CHECK(h.session.admin("/newcomers", h.now).rfind("newcomers: auto (open;", 0) == 0);
  CHECK(h.session.admin("/newcomers off", h.now).rfind("newcomers: off (only players with 60 minutes", 0) == 0);
  CHECK(join_id(h, 1, "Today", 2, 2) == Refused{RefuseReason::not_let_in});   // (60 minutes, but all of them today)
  h.clear();
  CHECK_FALSE(join_id(h, 2, "Regular", 1, 1));
  CHECK(welcomed(h, 2));
  CHECK(h.session.stats().newcomers_refused == 1);
  CHECK(h.session.admin("/newcomers auto", h.now).rfind("newcomers: auto (open;", 0) == 0);
  h.clear();
  CHECK_FALSE(join_id(h, 3, "Pest1", 3, 3));
  CHECK_FALSE(join_id(h, 4, "Pest2", 4, 4));
  REQUIRE(welcomed(h, 3));
  REQUIRE(welcomed(h, 4));
  const auto number = [&](ConnectionId id) { return std::to_string(all_to<Welcome>(h, id).front().player_number); };
  h.session.admin("/ban " + number(3), h.now);
  CHECK(h.session.stats().newcomers_closed == 0);
  h.session.admin("/ban " + number(4), h.now);
  CHECK(h.session.stats().newcomers_closed == 1);
  CHECK(h.session.admin("/newcomers", h.now).rfind("newcomers: auto, closed for 60 more minutes", 0) == 0);
  h.clear();
  CHECK(join_id(h, 5, "Newbie", 5, 5) == Refused{RefuseReason::not_let_in});
  h.clear();
  // With a ban kept, an older game cannot join the official game (it cannot prove who it is).
  CHECK(join_old(h, 6, "Old", 8) == Refused{RefuseReason::wrong_coop_version});
  CHECK(h.session.stats().old_games_refused == 1);
}

TEST_CASE("perma ban P3: the host's Banned players page: names and days only, Unban counts at once, never to a guest") {
  IdHost host;
  SessionConfig config = id_config(host);
  config.ask_new_players = false;   // (Phase 2's question is its own case)
  Harness h(config);
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  REQUIRE_FALSE(join_id(h, 2, "Zelda", 2, 3));
  h.run(500'000);
  REQUIRE_FALSE(all_to<LobbyBans>(h, 1).empty());   // (the host's game on the hosting PC: its page, empty)
  CHECK(all_to<LobbyBans>(h, 1).back() == LobbyBans{lobby_bans::rules, 0, 0, {}});
  CHECK(all_to<LobbyBans>(h, 2).empty());           // (a guest: never)
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  REQUIRE(host.list->bans() == 1);
  h.clear();
  h.run(500'000);
  auto pages = all_to<LobbyBans>(h, 1);
  REQUIRE(pages.size() == 1);   // (once a change)
  CHECK(pages[0].total == 1);
  REQUIRE(pages[0].rows.size() == 1);
  const LobbyBanRow& row = pages[0].rows[0];
  CHECK(row.kind == BanRowKind::ban);
  CHECK(row.number == 1);
  CHECK(row.day == *day_of("2026-12-17"));
  CHECK(row.ids >= 2);   // (her player id and PC: a count, never the ids)
  CHECK(row.name == "Zelda");
  CHECK(row.other.empty());
  h.run(2'000'000);
  CHECK(all_to<LobbyBans>(h, 1).size() == 1);   // (nothing changed: nothing more)
  // Turned away under a new name: the page's row says why, by names only.
  CHECK(join_id(h, 3, "Sheik", 2, 3) == Refused{RefuseReason::banned});
  h.clear();
  h.run(500'000);
  pages = all_to<LobbyBans>(h, 1);
  REQUIRE(pages.size() == 1);
  REQUIRE(pages[0].rows.size() == 2);
  const LobbyBanRow turned = pages[0].rows[1];
  CHECK(turned.kind == BanRowKind::turned_away);
  CHECK(turned.name == "Sheik");
  CHECK(turned.other == "Zelda");
  CHECK(turned.why != BanWhy::none);
  CHECK((turned.flags & ban_row::can_let_in) != 0);
  // A guest's edit is refused and told there is no page; a stale name changes nothing.
  REQUIRE_FALSE(join_id(h, 4, "Saria", 4, 4));
  REQUIRE(welcomed(h, 4));
  h.clear();
  h.receive(4, LobbyBanEdit{LobbyBanOp::unban, 1, "Zelda"}, kChannelSession);
  CHECK(host.list->bans() == 1);
  REQUIRE(all_to<LobbyBans>(h, 4).size() == 1);
  CHECK(all_to<LobbyBans>(h, 4)[0] == LobbyBans{});
  h.receive(1, LobbyBanEdit{LobbyBanOp::unban, 1, "Ganon"}, kChannelSession);
  CHECK(host.list->bans() == 1);
  CHECK(h.session.stats().ban_edits_refused == 2);
  // Unban: at once, no restart.
  h.clear();
  h.receive(1, LobbyBanEdit{LobbyBanOp::unban, 1, "Zelda"}, kChannelSession);
  CHECK(host.list->bans() == 0);
  REQUIRE_FALSE(all_to<LobbyBans>(h, 1).empty());
  CHECK(all_to<LobbyBans>(h, 1).back().total == 0);
  CHECK(h.session.stats().ban_edits == 1);
  h.run(5'000'000);
  h.clear();
  CHECK_FALSE(join_id(h, 5, "Zelda", 2, 3));
  CHECK(welcomed(h, 5));
  // No id in any log line (the page's edits log numbers and names only).
  for (const std::string& line : host.logs) {
    CHECK_MESSAGE(line.find(p_of(host, 2).substr(0, 12)) == std::string::npos, line);
  }
}

TEST_CASE("perma ban P3: Let in anyway on a turned-away player lets them in, the ban itself stays") {
  IdHost host;
  SessionConfig config = id_config(host);
  config.ask_new_players = false;
  Harness h(config);
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  REQUIRE_FALSE(join_id(h, 2, "Zelda", 2, 3));
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  CHECK(join_id(h, 3, "Mido", 5, 3) == Refused{RefuseReason::banned});   // her brother, on her PC
  h.clear();
  h.run(500'000);
  const auto pages = all_to<LobbyBans>(h, 1);
  REQUIRE_FALSE(pages.empty());
  std::optional<LobbyBanRow> mido;
  for (const LobbyBanRow& r : pages.back().rows) {
    if (r.kind == BanRowKind::turned_away && r.name == "Mido") mido = r;
  }
  REQUIRE(mido);
  CHECK(mido->why == BanWhy::same_pc);
  CHECK(mido->other == "Zelda");
  h.receive(1, LobbyBanEdit{LobbyBanOp::let_in, mido->number, "Mido"}, kChannelSession);
  CHECK(host.list->text().find("ok | 2026-12-17 | Mido | p:") != std::string::npos);
  CHECK(host.list->bans() == 1);
  CHECK(h.session.stats().ban_edits == 1);
  h.clear();
  CHECK_FALSE(join_id(h, 5, "Mido", 5, 3));
  CHECK(welcomed(h, 5));
  CHECK(join_id(h, 6, "Zelda", 2, 3) == Refused{RefuseReason::banned});   // (the ban stays)
}

TEST_CASE("perma ban P3: the page's window over a long list (60 and more)") {
  IdHost host;
  for (int i = 1; i <= 65; ++i) {
    BanCandidate c;
    char p[40];
    std::snprintf(p, sizeof p, "%032x", i);
    c.p = p;
    REQUIRE(host.list->add_ban(c, "Pest" + std::to_string(i), *day_of("2026-12-17")) == static_cast<std::size_t>(i));
  }
  SessionConfig config = id_config(host);
  config.ask_new_players = false;
  Harness h(config);
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  h.run(500'000);
  REQUIRE_FALSE(all_to<LobbyBans>(h, 1).empty());
  LobbyBans page = all_to<LobbyBans>(h, 1).back();
  CHECK(page.total == 65);
  CHECK(page.first == 0);
  REQUIRE(page.rows.size() == kMaxBanPageRows);
  CHECK(page.rows.front().name == "Pest1");
  CHECK(page.rows.back().number == 16);
  h.clear();
  h.receive(1, LobbyBanEdit{LobbyBanOp::show, 63, ""}, kChannelSession);
  page = all_to<LobbyBans>(h, 1).back();
  CHECK(page.first == 63);
  REQUIRE(page.rows.size() == 2);
  CHECK(page.rows[1].name == "Pest65");
  CHECK(page.rows[1].number == 65);
  h.receive(1, LobbyBanEdit{LobbyBanOp::show, 900, ""}, kChannelSession);
  page = all_to<LobbyBans>(h, 1).back();
  CHECK(page.first == 65);
  CHECK(page.rows.empty());
  // The window holds after a change (a new turned-away player): the same rows come again.
  h.receive(1, LobbyBanEdit{LobbyBanOp::show, 7, ""}, kChannelSession);
  h.clear();
  REQUIRE(host.list->remove(65));
  h.run(500'000);
  page = all_to<LobbyBans>(h, 1).back();
  CHECK(page.first == 7);
  CHECK(page.total == 64);
  CHECK(page.rows.front().name == "Pest8");
}

TEST_CASE("perma ban P3: the official game's admin id has the host's Lobby powers and the page, nobody else") {
  IdHost host;
  SessionConfig config = id_config(host, 0);
  config.dedicated = true;
  Harness h(config);
  REQUIRE_FALSE(join_id(h, 1, "Owner", 1, 1));
  REQUIRE_FALSE(join_id(h, 2, "Pest", 2, 2));
  REQUIRE(welcomed(h, 1));
  REQUIRE(welcomed(h, 2));
  const auto number = [&](ConnectionId id) { return all_to<Welcome>(h, id).front().player_number; };
  const std::uint8_t owner = number(1), pest = number(2);
  h.run(500'000);
  // design-official-game-host-rows-0145: no admin yet: nobody has the page, but each game is told at join, once,
  // that nobody here hosts (flags just no_host, no rows).
  REQUIRE(all_to<LobbyBans>(h, 1).size() == 1);
  CHECK(all_to<LobbyBans>(h, 1)[0] == LobbyBans{lobby_bans::no_host, 0, 0, {}});
  REQUIRE(all_to<LobbyBans>(h, 2).size() == 1);
  CHECK(all_to<LobbyBans>(h, 2)[0] == LobbyBans{lobby_bans::no_host, 0, 0, {}});
  // Not an admin: refused, and no page.
  h.receive(1, LobbyAction{LobbyActionKind::ban, pest}, kChannelSession);
  CHECK(h.session.player_count() == 2);
  REQUIRE_FALSE(all_to<LobbyResult>(h, 1).empty());
  CHECK(all_to<LobbyResult>(h, 1).back().result == LobbyResultCode::not_host);
  h.receive(1, LobbyBanEdit{LobbyBanOp::show, 0, ""}, kChannelSession);
  CHECK(all_to<LobbyBans>(h, 1).back().flags == lobby_bans::no_host);
  CHECK(all_to<LobbyBans>(h, 1).back().rows.empty());
  // The console makes the owner an admin: an admin line, never an entry.
  CHECK(h.session.admin("/admin " + std::to_string(owner), h.now) == "admin: done");
  CHECK(h.session.admin("/admin " + std::to_string(owner), h.now) == "admin: it was so already");
  CHECK(h.session.admin("/admins", h.now).rfind("admins: 1 (", 0) == 0);
  CHECK(host.list->entries() == 0);
  h.clear();
  h.run(500'000);
  REQUIRE_FALSE(all_to<LobbyBans>(h, 1).empty());
  CHECK(all_to<LobbyBans>(h, 1).back().flags == (lobby_bans::rules | lobby_bans::admin | lobby_bans::no_host));
  CHECK(all_to<LobbyBans>(h, 2).empty());   // (since the clear: told once at join, nothing more)
  // Its ban is kept, as the console's; its page lifts it.
  h.receive(1, LobbyAction{LobbyActionKind::ban, pest}, kChannelSession);
  CHECK(host.list->bans() == 1);
  CHECK(h.session.stats().lobby_admin_actions == 1);
  h.clear();
  CHECK(join_id(h, 3, "Pest2", 2, 2) == Refused{RefuseReason::banned});
  h.receive(1, LobbyBanEdit{LobbyBanOp::unban, 1, "Pest"}, kChannelSession);
  CHECK(host.list->bans() == 0);
  // Taken back: the page goes.
  CHECK(h.session.admin("/unadmin 1", h.now) == "unadmin: done");
  h.clear();
  h.run(500'000);
  REQUIRE_FALSE(all_to<LobbyBans>(h, 1).empty());
  CHECK(all_to<LobbyBans>(h, 1).back().flags == lobby_bans::no_host);
  h.receive(1, LobbyAction{LobbyActionKind::kick, pest}, kChannelSession);
  CHECK(all_to<LobbyResult>(h, 1).back().result == LobbyResultCode::not_host);
}

TEST_CASE("official game host rows: a dedicated server tells each game at join, before DIFFICULTY, nobody hosts") {
  IdHost host;
  SessionConfig config = id_config(host, 0);
  config.dedicated = true;
  Harness h(config);
  REQUIRE_FALSE(join_id(h, 1, "First", 1, 1));
  REQUIRE_FALSE(join_id(h, 2, "Second", 2, 2));
  for (const ConnectionId id : {ConnectionId{1}, ConnectionId{2}}) {
    const auto sent = h.to(id);
    // (DIFFICULTY is kept out of `sent`; HOST goes just before it, after the page)
    std::size_t bans_at = sent.size(), host_at = sent.size(), bans = 0;
    for (std::size_t i = 0; i < sent.size(); ++i) {
      if (std::holds_alternative<LobbyBans>(sent[i].message)) {
        if (bans++ == 0) bans_at = i;
        CHECK(std::get<LobbyBans>(sent[i].message) == LobbyBans{lobby_bans::no_host, 0, 0, {}});
      }
      if (std::holds_alternative<Host>(sent[i].message) && host_at == sent.size()) host_at = i;
    }
    CHECK(bans == 1);
    CHECK(bans_at < host_at);
  }
  // The first in still holds HOST (whose save it is) but no host's powers: a LOBBY_BAN_EDIT is refused.
  h.clear();
  h.receive(1, LobbyBanEdit{LobbyBanOp::show, 0, ""}, kChannelSession);
  REQUIRE(all_to<LobbyBans>(h, 1).size() == 1);
  CHECK(all_to<LobbyBans>(h, 1)[0] == LobbyBans{lobby_bans::no_host, 0, 0, {}});
  h.receive(2, LobbyBanEdit{LobbyBanOp::show, 0, ""}, kChannelSession);
  CHECK(all_to<LobbyBans>(h, 2).back().flags == lobby_bans::no_host);
}

TEST_CASE("official game host rows: a plain or public server never sends no_host") {
  for (const bool is_public : {false, true}) {
    IdHost host;
    SessionConfig config = id_config(host);
    if (is_public) config.public_game = true;
    Harness h(config);
    REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
    REQUIRE_FALSE(join_id(h, 2, "Zelda", 2, 2));
    h.run(500'000);
    h.receive(2, LobbyBanEdit{LobbyBanOp::show, 0, ""}, kChannelSession);
    for (const ConnectionId id : {ConnectionId{1}, ConnectionId{2}}) {
      for (const LobbyBans& page : all_to<LobbyBans>(h, id)) CHECK((page.flags & lobby_bans::no_host) == 0);
    }
  }
}

TEST_CASE("perma ban P3: a hosted game has no admin ids") {
  IdHost host;
  Harness h(id_config(host));
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  CHECK(h.session.admin("/admin 1", h.now).rfind("admins: only a server with no hosting game", 0) == 0);
  CHECK(host.list->admins().empty());
}

TEST_CASE("lobby: over the relay (this PC's address) a ban follows the key too") {
  Harness h;
  constexpr std::uint32_t kLoopback = 0x0100007F;
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1, kLoopback));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2, kLoopback));
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  h.clear();
  CHECK(join_keyed(h, 3, "Sheik", 2, kLoopback) == Refused{RefuseReason::banned});
  h.clear();
  CHECK_FALSE(join_keyed(h, 4, "Saria", 3, kLoopback));
}

TEST_CASE("lobby: a split-screen seat is kicked alone, its game stays and is told, never the host's own seat") {
  Harness h;
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2));
  h.receive(2, LocalJoin{1, "Saria"}, kChannelSession);
  h.receive(1, LocalJoin{1, "Mido"}, kChannelSession);
  REQUIRE(h.session.player_count() == 4);
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::kick, 4}, kChannelSession);  // Mido: the host's own seat
  CHECK(all_to<LobbyResult>(h, 1) ==
        std::vector<LobbyResult>{LobbyResult{LobbyActionKind::kick, 4, LobbyResultCode::is_host}});
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::ban, 3}, kChannelSession);  // Saria, Zelda's seat
  CHECK(h.session.player_count() == 3);
  CHECK(h.dropped.empty());  // Zelda's game stays
  CHECK(all_to<PlayerLeft>(h, 2) == std::vector<PlayerLeft>{PlayerLeft{3, LeaveReason::kicked}});
  CHECK(all_to<PlayerLeft>(h, 1) == std::vector<PlayerLeft>{PlayerLeft{3, LeaveReason::kicked}});
  // The banned seat cannot come back on that game, under any name.
  h.clear();
  h.receive(2, LocalJoin{1, "Ruto"}, kChannelSession);
  CHECK(local_joined_to(h, 2).reason == RefuseReason::banned);
  // Another seat of that game can.
  h.clear();
  h.receive(2, LocalJoin{2, "Ruto"}, kChannelSession);
  CHECK(local_joined_to(h, 2).player_number != 0);
}

TEST_CASE("lobby: two players in at once with one key (a copied kit) are muted and banned one at a time") {
  Harness h;
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2));
  REQUIRE_FALSE(join_keyed(h, 3, "Saria", 2));  // the same key as Zelda: known by name
  CHECK(h.session.stats().lobby_shared_key == 1);
  h.receive(1, LobbyAction{LobbyActionKind::mute_chat, 2}, kChannelSession);
  h.clear();
  h.receive(3, Chat{0, "not muted"}, kChannelSession);
  CHECK(all_to<Chat>(h, 1).size() == 1);
  h.receive(1, LobbyAction{LobbyActionKind::ban, 3}, kChannelSession);  // Saria, by name
  CHECK(h.session.player_count() == 2);  // Zelda stays
  h.clear();
  CHECK(join_keyed(h, 4, "Saria", 7) == Refused{RefuseReason::banned});
}

TEST_CASE("lobby: a sealed key that does not open counts, and that player is let in, known by name") {
  Harness h;
  h.join(1, "Link");
  h.auto_answer = false;
  h.connect(2);
  h.receive(2, hello_from("Zelda"), kChannelSession);
  const auto challenges = all_to<JoinChallenge>(h, 2);
  REQUIRE(challenges.size() == 1);
  JoinProof p{h.proof(h.password, challenges[0].nonce)};
  p.player_key = SealedPlayerKey{};  // not sealed with this connection's key
  h.receive(2, p, kChannelSession);
  CHECK(h.session.stats().lobby_bad_key == 1);
  CHECK(h.session.player_count() == 2);
}

TEST_CASE("lobby: a muted player who restarts the game and comes back renamed while the old one is still in stays muted") {
  Harness h;
  constexpr std::uint32_t kHome = 0x0A00A8C0;
  constexpr std::uint32_t kFriend = 0x0B00A8C0;
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2, kHome));
  h.receive(1, LobbyAction{LobbyActionKind::mute_voice, 2}, kChannelSession);
  h.receive(1, LobbyAction{LobbyActionKind::mute_chat, 2}, kChannelSession);
  h.clear();
  // The old connection has not timed out yet; the new game, same key, same address, a new name.
  const auto refused = join_keyed(h, 3, "Sheik", 2, kHome);
  REQUIRE_FALSE(refused);
  CHECK(h.session.stats().lobby_mutes_kept == 1);
  const auto told = all_to<LobbyMutes>(h, 1);
  REQUIRE(told.size() == 1);
  CHECK(told[0].flags == (lobby_mute::voice | lobby_mute::chat));
  h.clear();
  h.receive(3, Chat{0, "free?"}, kChannelSession);
  CHECK(all_to<Chat>(h, 1).empty());
  // A copied kit at another address: not muted for it.
  REQUIRE_FALSE(join_keyed(h, 4, "Impa", 2, kFriend));
  h.clear();
  h.receive(4, Chat{0, "hello"}, kChannelSession);
  CHECK(all_to<Chat>(h, 1).size() == 1);
}

TEST_CASE("flag digest: the host's to everyone else, a guest's ask to the host only, one per 10 s (design-flag-heal-0142)") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  FlagDigest d{0, 0x1234u, 10, 0, {}};
  d.buckets[5] = 77;
  h.receive(2, d, kChannelProgress);  // a guest's digest: dropped
  CHECK(h.sent.empty());
  CHECK(h.session.stats().flag_digests_refused == 1);
  h.receive(1, FlagDigestAsk{0, 0x1234u, {5}}, kChannelProgress);  // the host's ask: dropped
  CHECK(h.sent.empty());
  CHECK(h.session.stats().flag_digests_refused == 2);
  h.receive(1, d, kChannelProgress);
  CHECK(h.to(1).empty());
  for (ConnectionId id : {2u, 3u}) {
    const auto& got = h.to(id);
    REQUIRE(got.size() == 1);
    const auto* m = std::get_if<FlagDigest>(&got[0].message);
    REQUIRE(m != nullptr);
    CHECK(m->player_number == 1);
    CHECK(m->buckets[5] == 77);
    CHECK(got[0].channel == kChannelProgress);
  }
  h.clear();
  h.receive(1, d, kChannelProgress);  // again at once: over the rate
  CHECK(h.sent.empty());
  CHECK(h.session.stats().flag_digests_limited == 1);
  h.receive(3, FlagDigestAsk{0, 0x1234u, {5, 9}}, kChannelProgress);
  CHECK(h.to(2).empty());
  CHECK(h.to(3).empty());
  const auto& asked = h.to(1);
  REQUIRE(asked.size() == 1);
  CHECK(std::get<FlagDigestAsk>(asked[0].message) == FlagDigestAsk{3, 0x1234u, {5, 9}});
  h.clear();
  h.now += 10'000'000;  // (the clock only: no tick, so nobody times out)
  h.receive(1, d, kChannelProgress);  // 10 s later: relayed again
  CHECK(h.to(2).size() == 1);
  CHECK(h.session.stats().flag_digests_relayed == 3);
}

TEST_CASE("boss alive: the host's only, relayed to everyone else after its FLAG_RESET, never kept (row 159)") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  h.receive(2, BossAlive{0, 0x0020, 0x0020}, kChannelProgress);  // not the host
  CHECK(h.sent.empty());
  CHECK(h.session.stats().boss_alive_refused == 1);
  h.receive(1, FlagReset{0, {flag(5, 1)}}, kChannelProgress);
  h.receive(1, BossAlive{0, 0x03e0, 0x0020}, kChannelProgress);
  for (ConnectionId id : {2u, 3u}) {
    const auto& got = h.to(id);
    REQUIRE(got.size() == 2);
    CHECK(std::holds_alternative<FlagReset>(got[0].message));
    const auto* m = std::get_if<BossAlive>(&got[1].message);
    REQUIRE(m != nullptr);
    CHECK(*m == BossAlive{1, 0x03e0, 0x0020});
    CHECK(got[1].channel == kChannelProgress);
  }
  CHECK(h.to(1).empty());
  CHECK(h.session.stats().boss_alive_relayed == 1);
  // A later joiner is not told (it takes the host's save).
  h.clear();
  h.join(4, "Impa");
  for (const auto& sent : h.to(4)) CHECK_FALSE(std::holds_alternative<BossAlive>(sent.message));
}

TEST_CASE("boss heart: two claims at once give one heart container, the first one's, to everyone") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  // Both games picked it up in the same moment; the server takes the first it got.
  h.receive(2, BossHeart{0, 4, false, 16}, kChannelSession);
  h.receive(1, BossHeart{0, 4, false, 16}, kChannelSession);
  const BossHeart won{2, 4, true, 16};
  // Player 1 (the loser) gets the winner's answer twice (the broadcast, then its own claim's), the
  // others once: every game raises to 16 and never past it, so each gets exactly one +1.
  for (ConnectionId id : {1u, 2u, 3u}) {
    for (const auto& s : h.to(id)) {
      const auto* m = std::get_if<BossHeart>(&s.message);
      REQUIRE(m != nullptr);
      CHECK(*m == won);
    }
  }
  CHECK(h.to(1).size() == 2);
  CHECK(h.to(2).size() == 1);
  CHECK(h.to(3).size() == 1);
  CHECK(h.session.stats().boss_hearts_given == 1);
  CHECK(h.session.stats().boss_hearts_late == 1);
  // Another boss is its own container.
  h.clear();
  h.receive(3, BossHeart{0, 5, false, 20}, kChannelSession);
  CHECK(only_message_to<BossHeart>(h, 1) == BossHeart{3, 5, true, 20});
}

TEST_CASE("boss heart: the winner leaving right after its claim takes nothing from the others") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(1, BossHeart{0, 0, false, 16}, kChannelSession);
  h.session.disconnected(1, h.now);  // in the grab's moment
  CHECK(h.session.stats().boss_hearts_given == 1);
  bool got = false;
  for (const auto& s : h.to(2)) {
    if (const auto* m = std::get_if<BossHeart>(&s.message)) got = *m == BossHeart{1, 0, true, 16};
  }
  CHECK(got);
  // Its game coming back (or the other's late pickup) gets the same answer, no second heart.
  h.clear();
  h.receive(2, BossHeart{0, 0, false, 20}, kChannelSession);
  int answers = 0;  // (the leave's own messages may come with it)
  for (const auto& s : h.to(2)) {
    if (const auto* m = std::get_if<BossHeart>(&s.message)) {
      ++answers;
      CHECK(*m == BossHeart{1, 0, true, 16});
    }
  }
  CHECK(answers == 1);
  CHECK(h.session.stats().boss_hearts_given == 1);
}

TEST_CASE("boss heart: a client cannot send the server's answer") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(1, BossHeart{0, 0, true, 16}, kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().boss_hearts_refused == 1);
  h.receive(1, BossHeart{0, 0, false, 16}, kChannelSession);  // a claim still counts afterwards
  CHECK(h.session.stats().boss_hearts_given == 1);
}

TEST_CASE("boss scene: relayed to everyone else with the sender's number") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  h.receive(1, BossScene{0, "InsideTheDekuTree", 0, BossSceneKind::intro_start, {1.0f, 2.0f, 3.0f}},
            kChannelSession);
  const BossScene relayed{1, "InsideTheDekuTree", 0, BossSceneKind::intro_start, {1.0f, 2.0f, 3.0f}};
  CHECK(only_message_to<BossScene>(h, 2) == relayed);
  CHECK(only_message_to<BossScene>(h, 3) == relayed);
  CHECK(h.to(1).empty());
}

TEST_CASE("bsc-scenes-ledger: one boss end line per fight, a missing line per player that lacks a scene") {
  std::vector<std::string> lines;
  SessionConfig config = quiet_config();  // players stay while the clock runs
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  const auto ends = [&lines] {
    std::vector<std::string> out;
    for (const auto& l : lines) {
      if (l.rfind("boss end: ", 0) == 0) out.push_back(l);
    }
    return out;
  };
  // Gohma's room (0): all three in it, intro and fight there.
  for (std::uint8_t p = 1; p <= 3; ++p) {
    h.receive(p, BossRoom{0, "InsideTheDekuTree", 0, BossState::in_room}, kChannelSession);
    h.receive(p, BossRoom{0, "InsideTheDekuTree", 0, BossState::intro_end}, kChannelSession);
  }
  h.receive(1, BossScene{0, "InsideTheDekuTree", 0, BossSceneKind::intro_start, {}}, kChannelSession);
  h.run(60 * 250'000);
  CHECK(ends().empty());  // no death yet: no line
  // Player 1's game takes the death; 1 and 2 play it to its end; 3's game never says its end.
  h.receive(1, BossScene{0, "InsideTheDekuTree", 0, BossSceneKind::outro_start, {}}, kChannelSession);
  h.run(10 * 1'000'000);
  h.receive(1, BossScene{0, "InsideTheDekuTree", 0, BossSceneKind::outro_end, {}}, kChannelSession);
  h.receive(2, BossScene{0, "InsideTheDekuTree", 0, BossSceneKind::outro_end, {}}, kChannelSession);
  for (std::uint8_t p = 1; p <= 3; ++p) {
    h.receive(p, BossRoom{0, "InsideTheDekuTree", 0, BossState::defeated}, kChannelSession);
  }
  h.run(29 * 1'000'000);
  CHECK(ends().empty());  // 30 s after the first end
  h.run(2 * 1'000'000);
  REQUIRE(ends().size() == 2);
  CHECK(ends()[0] == "boss end: InsideTheDekuTree (boss 0): players 3 intro 3 outro 2 beaten 3");
  CHECK(ends()[1] == "boss end: InsideTheDekuTree (boss 0): missing outro from player 3 (no cutscene there since the death)");
  // The fight is closed: a late end or a new room message of that boss adds nothing.
  h.receive(3, BossScene{0, "InsideTheDekuTree", 0, BossSceneKind::outro_end, {}}, kChannelSession);
  h.receive(3, BossRoom{0, "InsideTheDekuTree", 0, BossState::in_room}, kChannelSession);
  h.run(200 * 1'000'000);
  CHECK(ends().size() == 2);
}

TEST_CASE("bsc-scenes-ledger: a solo fight logs no boss end line") {
  std::vector<std::string> lines;
  SessionConfig config = quiet_config();  // players stay while the clock runs
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");  // in the session, never in the fight
  h.receive(1, BossRoom{0, "DodongoCavern", 1, BossState::intro_end}, kChannelSession);
  h.receive(1, BossScene{0, "DodongoCavern", 1, BossSceneKind::outro_start, {}}, kChannelSession);
  h.run(200 * 1'000'000);  // past the longest wait, with no end heard
  for (const auto& l : lines) CHECK(l.rfind("boss end: ", 0) == std::string::npos);
}

TEST_CASE("bsc-scenes-ledger: no boss room (Ganon): outro alone judged, a player who left is no one missing") {
  std::vector<std::string> lines;
  SessionConfig config = quiet_config();  // players stay while the clock runs
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.receive(1, BossScene{0, "FinalBattleField", 9, BossSceneKind::intro_start, {}}, kChannelSession);
  h.receive(3, BossScene{0, "FinalBattleField", 9, BossSceneKind::intro_end, {}}, kChannelSession);
  h.session.disconnected(3, h.now);  // left mid-fight: not judged
  h.receive(1, BossScene{0, "FinalBattleField", 9, BossSceneKind::outro_start, {}}, kChannelSession);
  h.receive(2, BossScene{0, "FinalBattleField", 9, BossSceneKind::outro_end, {}}, kChannelSession);
  h.run(31 * 1'000'000);  // 30 s after player 2's end
  std::vector<std::string> ends;
  for (const auto& l : lines) {
    if (l.rfind("boss end: ", 0) == 0) ends.push_back(l);
  }
  REQUIRE(ends.size() == 1);
  CHECK(ends[0] == "boss end: FinalBattleField (boss 9): players 2 intro 1 outro 2 beaten 0 (no boss room: outro only)");
}

TEST_CASE("bsc-scenes-fix-close-0144: a player out of the boss room at the death is away, no missing line") {
  std::vector<std::string> lines;
  SessionConfig config = quiet_config();  // players stay while the clock runs
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.join(4, "Darunia");
  // Dodongo's room (1): 1, 2 and 3 in it for the intro; 3 walks out (or dies out of it) before the kill; 4 only
  // passed through the room's door (in_room, then left) and was never in the fight.
  for (std::uint8_t p = 1; p <= 3; ++p) {
    h.receive(p, BossRoom{0, "DodongoCavern", 1, BossState::in_room}, kChannelSession);
    h.receive(p, BossRoom{0, "DodongoCavern", 1, BossState::intro_end}, kChannelSession);
  }
  h.receive(4, BossRoom{0, "DodongoCavern", 1, BossState::in_room}, kChannelSession);
  h.receive(4, BossRoom{0, "DodongoCavern", 1, BossState::left}, kChannelSession);
  h.receive(3, BossRoom{0, "DodongoCavern", 1, BossState::left}, kChannelSession);
  h.receive(1, BossScene{0, "DodongoCavern", 1, BossSceneKind::outro_start, {}}, kChannelSession);
  h.receive(1, BossScene{0, "DodongoCavern", 1, BossSceneKind::outro_end, {}}, kChannelSession);
  h.receive(2, BossScene{0, "DodongoCavern", 1, BossSceneKind::outro_end, {}}, kChannelSession);
  for (std::uint8_t p = 1; p <= 2; ++p) {
    h.receive(p, BossRoom{0, "DodongoCavern", 1, BossState::defeated}, kChannelSession);
    h.receive(p, BossRoom{0, "DodongoCavern", 1, BossState::left}, kChannelSession);  // the warp, after the death
  }
  h.run(31 * 1'000'000);
  std::vector<std::string> ends;
  for (const auto& l : lines) {
    if (l.rfind("boss end: ", 0) == 0) ends.push_back(l);
  }
  REQUIRE(ends.size() == 1);
  CHECK(ends[0] == "boss end: DodongoCavern (boss 1): players 2 intro 2 outro 2 beaten 2 away 2");
}

TEST_CASE("bsc-scenes-fix-close-0144: back in the room before the death counts, a game that ran the death counts") {
  std::vector<std::string> lines;
  SessionConfig config = quiet_config();  // players stay while the clock runs
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  for (std::uint8_t p = 1; p <= 3; ++p) {
    h.receive(p, BossRoom{0, "InsideTheDekuTree", 0, BossState::in_room}, kChannelSession);
  }
  // 2: a Game Over out of the room, then back in (in_room) before the kill; it never says its end.
  h.receive(2, BossRoom{0, "InsideTheDekuTree", 0, BossState::left}, kChannelSession);
  h.receive(2, BossRoom{0, "InsideTheDekuTree", 0, BossState::in_room}, kChannelSession);
  // 3: out of the room, but its game ran the death (an outro_end): in the fight.
  h.receive(3, BossRoom{0, "InsideTheDekuTree", 0, BossState::left}, kChannelSession);
  h.receive(1, BossScene{0, "InsideTheDekuTree", 0, BossSceneKind::outro_start, {}}, kChannelSession);
  h.receive(1, BossScene{0, "InsideTheDekuTree", 0, BossSceneKind::outro_end, {}}, kChannelSession);
  h.receive(3, BossScene{0, "InsideTheDekuTree", 0, BossSceneKind::outro_end, {}}, kChannelSession);
  h.receive(1, BossRoom{0, "InsideTheDekuTree", 0, BossState::defeated}, kChannelSession);
  h.run(31 * 1'000'000);
  std::vector<std::string> ends;
  for (const auto& l : lines) {
    if (l.rfind("boss end: ", 0) == 0) ends.push_back(l);
  }
  REQUIRE(ends.size() == 4);
  CHECK(ends[0] == "boss end: InsideTheDekuTree (boss 0): players 3 intro 0 outro 2 beaten 1");
  CHECK(ends[1] == "boss end: InsideTheDekuTree (boss 0): missing intro from player 1");
  CHECK(ends[2] == "boss end: InsideTheDekuTree (boss 0): missing intro, outro, beaten from player 2 (no cutscene there since the death)");
  CHECK(ends[3] == "boss end: InsideTheDekuTree (boss 0): missing intro, beaten from player 3");
}

TEST_CASE("fix-deku-tree-missing-outro-0152: a player who still watches the death scene is waited for") {
  std::vector<std::string> lines;
  SessionConfig config = quiet_config();  // players stay while the clock runs
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  const auto ends = [&lines] {
    std::vector<std::string> out;
    for (const auto& l : lines) {
      if (l.rfind("boss end: ", 0) == 0) out.push_back(l);
    }
    return out;
  };
  // A run's Phantom Ganon (room 3): the owner (2) skips its death scene after 8 s, the host (1) watches it for 47 s.
  for (std::uint8_t p = 1; p <= 2; ++p) {
    h.receive(p, BossRoom{0, "ForestTemple", 3, BossState::intro_end}, kChannelSession);
  }
  h.receive(2, BossScene{0, "ForestTemple", 3, BossSceneKind::outro_start, {}}, kChannelSession);
  h.receive(2, BossRoom{0, "ForestTemple", 3, BossState::defeated}, kChannelSession);
  h.receive(1, PlayerStatus{0, status::in_cutscene}, kChannelSession);
  h.run(8 * 1'000'000);
  h.receive(2, BossScene{0, "ForestTemple", 3, BossSceneKind::outro_end, {}}, kChannelSession);

  SUBCASE("its end comes after the 30 s: nothing is missing") {
    h.run(39 * 1'000'000);
    CHECK(ends().empty());
    h.receive(1, PlayerStatus{0, 0}, kChannelSession);  // the status first, its messages a moment later
    h.run(1 * 1'000'000);
    CHECK(ends().empty());
    h.receive(1, BossScene{0, "ForestTemple", 3, BossSceneKind::outro_end, {}}, kChannelSession);
    h.receive(1, BossRoom{0, "ForestTemple", 3, BossState::defeated}, kChannelSession);
    h.run(6 * 1'000'000);
    REQUIRE(ends().size() == 1);
    CHECK(ends()[0] == "boss end: ForestTemple (boss 3): players 2 intro 2 outro 2 beaten 2");
  }
  SUBCASE("its scene ended and no end was said: the line says so") {
    h.run(39 * 1'000'000);
    h.receive(1, PlayerStatus{0, 0}, kChannelSession);
    h.run(6 * 1'000'000);
    REQUIRE(ends().size() == 2);
    CHECK(ends()[1] == "boss end: ForestTemple (boss 3): missing outro, beaten from player 1 "
                       "(in a cutscene or a talk for 47 s after the death, no end said)");
  }
  SUBCASE("a scene that never ends is not waited for without end") {
    h.run(280 * 1'000'000);
    CHECK(ends().empty());
    h.run(20 * 1'000'000);
    REQUIRE(ends().size() == 2);
    CHECK(ends()[1] == "boss end: ForestTemple (boss 3): missing outro, beaten from player 1 (still in a cutscene, 300 s)");
  }
  SUBCASE("a talk or an item get is not called the death scene: the line says how long it was") {
    h.receive(1, PlayerStatus{0, 0}, kChannelSession);
    h.run(31 * 1'000'000);
    REQUIRE(ends().size() == 2);
    CHECK(ends()[1] == "boss end: ForestTemple (boss 3): missing outro, beaten from player 1 "
                       "(in a cutscene or a talk for 8 s after the death, no end said)");
  }
  SUBCASE("it leaves a scene that hangs, after the time the fight would have closed: its line is not lost") {
    h.run(100 * 1'000'000);
    CHECK(ends().empty());
    h.session.disconnected(1, h.now);
    REQUIRE(ends().size() == 1);
    CHECK(ends()[0] == "boss end: ForestTemple (boss 3): missing outro, beaten from player 1 "
                       "(still in a cutscene, 108 s), who left now");
    h.run(300 * 1'000'000);
    CHECK(ends().size() == 1);
  }
  SUBCASE("a player back after the death whose own fight is still on is judged") {
    h.receive(3, BossRoom{0, "ForestTemple", 3, BossState::intro_end}, kChannelSession);
    h.receive(1, BossScene{0, "ForestTemple", 3, BossSceneKind::outro_end, {}}, kChannelSession);
    h.receive(1, BossRoom{0, "ForestTemple", 3, BossState::defeated}, kChannelSession);
    h.run(31 * 1'000'000);
    REQUIRE(ends().size() == 2);
    CHECK(ends()[1] == "boss end: ForestTemple (boss 3): missing outro, beaten from player 3 "
                       "(no cutscene there since the death)");
  }
  SUBCASE("it leaves while its scene runs: no one is waited for") {
    h.session.disconnected(1, h.now);
    h.run(31 * 1'000'000);
    CHECK(ends().empty());  // one player left in it: no line, as before
    h.run(300 * 1'000'000);
    CHECK(ends().empty());
  }
  SUBCASE("a player first heard of in the room after the death was not in the fight") {
    h.receive(3, BossRoom{0, "ForestTemple", 3, BossState::in_room}, kChannelSession);
    h.receive(1, BossScene{0, "ForestTemple", 3, BossSceneKind::outro_end, {}}, kChannelSession);
    h.receive(1, BossRoom{0, "ForestTemple", 3, BossState::defeated}, kChannelSession);
    h.run(31 * 1'000'000);
    REQUIRE(ends().size() == 1);
    CHECK(ends()[0] == "boss end: ForestTemple (boss 3): players 2 intro 2 outro 2 beaten 2 away 1");
  }
}

TEST_CASE("a boss never goes to a game whose boss has not begun its fight (unready), by hit or by being near") {
  OwnerHarness h(stun_handover(quiet_config()));
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  ObjectPresent unready = present_in("Field", {placed(7)});
  unready.objects[0].flags = object_presence::unready;  // player 2 has not played the intro
  h.receive(2, unready, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // a fight
  h.stand(1, 12);
  h.stand(2, 3);
  h.clear();
  h.run(20 * kSecond);  // clearly nearer, for long: still not moved
  CHECK(h.asks() == 0);
  // A stun (DAMAGE 0) is the hit that hands a boss over (gohma-sync); still counts...
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  CHECK(messages_to<Damage>(h, 1).size() == 1);
  CHECK(messages_to<HandoverAsk>(h, 1).empty());  // ...but takes no boss
  CHECK(h.session.stats().boss_to_near == 0);
  CHECK(h.session.stats().boss_to_hitter == 0);
  // Once its intro has played there (no unready bit), the rules apply again.
  h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
  h.run(3 * kSecond);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
}

namespace {
ObjectPresent boss_presence(std::uint8_t flags) {
  ObjectPresent p = present_in("Field", {placed(7)});
  p.objects[0].flags = flags;
  return p;
}
}  // namespace

TEST_CASE("boss-copy-b: a game whose boss has not played its intro never takes it by its copy's chase or by being near") {
  OwnerHarness h;
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  // Player 2's copy on the ceiling looks at its Link (targeting), its intro not played (unready).
  h.receive(2, boss_presence(object_presence::awake | object_presence::targeting | object_presence::unready),
            kChannelOwnership);
  h.stand(1, 40);
  h.stand(2, 3);
  h.clear();
  h.run(10 * kSecond);
  CHECK(h.asks() == 0);
  CHECK(h.session.stats().handover_chased == 0);
  // Its intro played (no unready bit): the chase rule applies again.
  h.receive(2, boss_presence(object_presence::awake | object_presence::targeting), kChannelOwnership);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(h.session.stats().handover_chased == 1);
}

TEST_CASE("boss-copy-b: a boss owned by a game that has not played its intro goes to one that has") {
  OwnerHarness h;
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  // Both unready (no intro played anywhere yet): it stays.
  h.receive(1, boss_presence(object_presence::awake | object_presence::unready), kChannelOwnership);
  h.receive(2, boss_presence(object_presence::awake | object_presence::unready), kChannelOwnership);
  h.stand(1, 3);
  h.stand(2, 30);
  h.clear();
  h.run(2 * kSecond);
  CHECK(h.asks() == 0);
  // Player 2's own intro began the fight there (ready): the boss goes to it at once, far or not.
  h.receive(2, boss_presence(object_presence::awake), kChannelOwnership);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(h.session.stats().boss_to_ready == 1);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  // The unready game is not given it back by the rules.
  h.clear();
  h.stand(1, 30);
  h.stand(2, 60);
  h.run(10 * kSecond);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
}

namespace {
ObjectState boss_state(const std::string& animation) {
  ObjectState s = state_at(0, 11);
  s.animation = Animation{animation, 1.0f, 1.0f};
  return s;
}
}  // namespace

TEST_CASE("row 164 follow-up: a boss leaves an owner held in a cutscene of its own, never in the boss's own event") {
  OwnerHarness h;
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, boss_presence(object_presence::awake), kChannelOwnership);
  h.receive(2, boss_presence(object_presence::awake), kChannelOwnership);
  h.stand(1, 3);
  h.stand(2, 5);
  SUBCASE("the boss fights on (its own move): asked over after fight_owner_cutscene_us") {
    h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Walk")}, kChannelObjectSamples);
    h.receive(1, PlayerStatus{0, status::in_cutscene}, kChannelSession);  // an item get, Navi's talk
    h.clear();
    h.run(2 * kSecond);
    CHECK(h.asks() == 0);  // a short event keeps it
    h.run(2 * kSecond);
    CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    CHECK(h.session.stats().boss_from_cutscene == 1);
  }
  SUBCASE("the boss plays its own event (an intro or phase change every game is in): kept") {
    h.receive(1, ObjectSample{0, placed(7), 0, boss_state("C01-Enemy_DungeonBoss_Gohma-A-0")}, kChannelObjectSamples);
    h.receive(1, PlayerStatus{0, status::in_cutscene}, kChannelSession);
    h.clear();
    h.run(6 * kSecond);
    CHECK(h.asks() == 0);
    CHECK(h.session.stats().boss_from_cutscene == 0);
  }
  SUBCASE("the other game is in a cutscene too: kept") {
    h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Walk")}, kChannelObjectSamples);
    h.receive(1, PlayerStatus{0, status::in_cutscene}, kChannelSession);
    h.receive(2, PlayerStatus{0, status::in_cutscene}, kChannelSession);
    h.clear();
    h.run(6 * kSecond);
    CHECK(h.asks() == 0);
  }
}

TEST_CASE("pr-navi-01112: a boss whose AI runs in its owner's cutscene (a grab, an attack, a new move) is kept") {
  // A boss that holds or throws its owner's Link plays that as an event in its owner's game (Morpha's tentacle), its
  // AI running: never handed over from that. Only a boss standing in one move while its owner's event runs is.
  OwnerHarness h;
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, boss_presence(object_presence::awake), kChannelOwnership);
  h.receive(2, boss_presence(object_presence::awake), kChannelOwnership);
  h.stand(1, 3);
  h.stand(2, 5);
  SUBCASE("in its attack (attack_hold_max_us): kept") {
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, true, "Grab")}, kChannelObjectSamples);
    h.receive(1, PlayerStatus{0, status::in_cutscene}, kChannelSession);
    h.clear();
    h.run(6 * kSecond);
    CHECK(h.asks() == 0);
    CHECK(h.session.stats().boss_from_cutscene == 0);
  }
  SUBCASE("a piece of it holds its owner's Link (row 232): kept") {
    h.receive(1, boss_presence(object_presence::awake | object_presence::grabbed_here), kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Walk")}, kChannelObjectSamples);
    h.receive(1, PlayerStatus{0, status::in_cutscene}, kChannelSession);
    h.clear();
    h.run(6 * kSecond);
    CHECK(h.session.stats().boss_from_cutscene == 0);
  }
  SUBCASE("its move changes every second: kept, once one move stands fight_owner_cutscene_us: asked over") {
    h.receive(1, PlayerStatus{0, status::in_cutscene}, kChannelSession);
    const char* moves[] = {"Walk", "Turn", "Walk", "Turn", "Walk", "Turn"};
    for (const char* m : moves) {
      h.receive(1, ObjectSample{0, placed(7), 0, boss_state(m)}, kChannelObjectSamples);
      h.run(1 * kSecond);
    }
    CHECK(h.session.stats().boss_from_cutscene == 0);
    h.clear();
    h.run(4 * kSecond);
    CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    CHECK(h.session.stats().boss_from_cutscene == 1);
  }
}

TEST_CASE("row 164 follow-up: fight_owner_cutscene_us 0 keeps a boss with an owner in a cutscene") {
  SessionConfig config = quiet_config();
  config.fight_owner_cutscene_us = 0;
  OwnerHarness h(config);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, boss_presence(object_presence::awake), kChannelOwnership);
  h.receive(2, boss_presence(object_presence::awake), kChannelOwnership);
  h.stand(1, 3);
  h.stand(2, 5);
  h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Walk")}, kChannelObjectSamples);
  h.receive(1, PlayerStatus{0, status::in_cutscene}, kChannelSession);
  h.clear();
  h.run(6 * kSecond);
  CHECK(h.asks() == 0);
}

TEST_CASE("row 189: a ready owner that stands still keeps its boss from a game that has not begun the fight") {
  OwnerHarness h;
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, boss_presence(object_presence::awake), kChannelOwnership);  // its intro played: in its fight
  h.receive(2, boss_presence(object_presence::awake | object_presence::unready), kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
  h.stand(1, 3);
  h.stand(2, 5);
  h.receive(1, PlayerStatus{0, status::loading}, kChannelSession);  // unfit: it would give the boss up
  h.clear();
  h.run(5 * kSecond);
  CHECK(h.asks() == 0);
  CHECK(h.session.stats().boss_kept_from_unready > 0);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  // The other game's fight begins (ready): now it is asked over.
  h.receive(2, boss_presence(object_presence::awake), kChannelOwnership);
  h.run(kSecond);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
}

TEST_CASE("fix-ganon-intro-guest-black-0152: a downed owner's enemy waits for it, not for a game that lists it unready") {
  // Ganon's helpers: player 1 fights him and goes down, player 2 has no Ganon yet (unready).
  OwnerHarness h;
  h.receive(1, boss_presence(object_presence::awake), kChannelOwnership);
  h.receive(2, boss_presence(object_presence::awake | object_presence::unready), kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
  h.stand(1, 3);
  h.stand(2, 5);
  h.receive(1, PlayerStatus{0, status::loading}, kChannelSession);
  h.clear();
  h.run(5 * kSecond);
  CHECK(h.asks() == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  // He stands in player 2's game now: it may have it.
  h.receive(2, boss_presence(object_presence::awake), kChannelOwnership);
  h.run(kSecond);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
}

TEST_CASE("row 189: with no game ready, an owner that stands still gives its boss on as before") {
  OwnerHarness h;
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, boss_presence(object_presence::awake | object_presence::unready), kChannelOwnership);
  h.receive(2, boss_presence(object_presence::awake | object_presence::unready), kChannelOwnership);
  h.stand(1, 3);
  h.stand(2, 5);
  h.receive(1, PlayerStatus{0, status::loading}, kChannelSession);
  h.clear();
  h.run(5 * kSecond);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(h.session.stats().boss_kept_from_unready == 0);
}

// Row 361 (meeshmouse, 3 players): King Dodongo rolled on in the lava pit for good. His roll downs Links; an owner
// downed mid-roll handed him over at once, and the new owner's AI chose again from where he was (a roll toward its
// own Link, across the pit). A rolling boss now stays with an owner whose game still runs the roll, until it ends.
namespace {
void row361_rolling_boss(bool three) {
  SessionConfig config = quiet_config();
  std::vector<std::string> lines;
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  OwnerHarness h(config);
  if (three) {
    h.join(3, "Saria");
    h.receive(3, boss_presence(object_presence::awake), kChannelOwnership);
    h.stand(3, 4);
  }
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, boss_presence(object_presence::awake), kChannelOwnership);
  h.receive(2, boss_presence(object_presence::awake), kChannelOwnership);
  h.stand(1, 3);
  h.stand(2, 5);
  h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Rolling_Start")}, kChannelObjectSamples);
  h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Rolling_Loop")}, kChannelObjectSamples);
  h.clear();
  auto said = [&lines] {
    return std::count_if(lines.begin(), lines.end(), [](const std::string& line) {
      return line.starts_with("boss roll: ") && line.find("of player 1 rolls on in its owner's game") != std::string::npos &&
             line.find("(row 361)") != std::string::npos;
    });
  };
  SUBCASE("downed mid-roll: kept to the roll's end, then asked over") {
    h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
    h.run(3 * kSecond);
    CHECK(h.asks() == 0);
    CHECK(h.session.stats().boss_kept_mid_roll > 0);
    CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
    h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Rolling_Impact")}, kChannelObjectSamples);
    h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Rolling_End")}, kChannelObjectSamples);
    h.run(kSecond);
    CHECK(h.asks() == 0);
    CHECK(said() == 1);  // one line a roll, however many ticks it held
    h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Walk")}, kChannelObjectSamples);  // the roll is over
    h.run(kSecond);
    CHECK(h.asks() == 1);
  }
  SUBCASE("dead mid-roll: kept the same") {
    h.receive(1, PlayerStatus{0, status::dead}, kChannelSession);
    h.run(3 * kSecond);
    CHECK(h.asks() == 0);
    CHECK(said() == 1);
  }
  SUBCASE("loading mid-roll: its game has no boss now: asked over at once") {
    h.receive(1, PlayerStatus{0, status::loading}, kChannelSession);
    h.run(kSecond);
    CHECK(h.asks() == 1);
    CHECK(h.session.stats().boss_kept_mid_roll == 0);
  }
  SUBCASE("paused mid-roll: its boss stands still: asked over as before") {
    h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
    h.run(10 * kSecond);
    CHECK(h.asks() == 1);
    CHECK(h.session.stats().boss_kept_mid_roll == 0);
  }
  SUBCASE("held in a cutscene of its own mid-roll: its boss stands in the event: asked over as before, not held") {
    // (review-a105-1: owner_in_own_cutscene fires only once the boss's samples stood fight_owner_cutscene_us; held
    // on, he would stand still on every screen up to boss_roll_hold_max_us)
    h.receive(1, PlayerStatus{0, status::in_cutscene}, kChannelSession);
    h.run(2 * kSecond);
    CHECK(h.asks() == 0);  // (a short event keeps it, as for any boss)
    h.run(2 * kSecond);
    CHECK(h.asks() == 1);
    CHECK(h.session.stats().boss_kept_mid_roll == 0);
    CHECK(said() == 0);
  }
  SUBCASE("a roll that never ends is held at most boss_roll_hold_max_us") {
    h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
    h.run(10 * kSecond);
    CHECK(h.asks() == 0);
    h.run(6 * kSecond);
    CHECK(h.asks() == 1);
  }
  SUBCASE("no roll: a downed owner gives its boss up at once, as before") {
    h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Walk")}, kChannelObjectSamples);
    h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
    h.run(kSecond);
    CHECK(h.asks() == 1);
    CHECK(h.session.stats().boss_kept_mid_roll == 0);
  }
}
}  // namespace

TEST_CASE("row 361: a rolling boss stays with a downed or dead owner until its roll ends (2 players)") {
  row361_rolling_boss(false);
}

TEST_CASE("row 361: a rolling boss stays with a downed or dead owner until its roll ends (3 players)") {
  row361_rolling_boss(true);
}

TEST_CASE("row 361: boss_roll_hold_max_us 0 hands a rolling boss over from a downed owner at once") {
  SessionConfig config = quiet_config();
  config.boss_roll_hold_max_us = 0;
  OwnerHarness h(config);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, boss_presence(object_presence::awake), kChannelOwnership);
  h.receive(2, boss_presence(object_presence::awake), kChannelOwnership);
  h.stand(1, 3);
  h.stand(2, 5);
  h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Rolling_Loop")}, kChannelObjectSamples);
  h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
  h.clear();
  h.run(kSecond);
  CHECK(h.asks() == 1);
}

// fix-kd-down-stall-0144 (rows 1114 1116 1138 1139): King Dodongo lay 'Down' 25 s at one life. His 'Down' is his
// owner's own interrupt (the bomb) and its chance time ends there on its own counter; a game given him in it never
// ran it (no chance time: no hit took life; nothing ended it). A stunned boss now stays with an owner whose game still
// runs the stun, as a rolling one does (row 361), until it ends, at most boss_stun_hold_max_us.
TEST_CASE("fix-kd-down-stall-0144: a stunned boss stays with a downed or dead owner until its stun ends") {
  SessionConfig config = quiet_config();
  std::vector<std::string> lines;
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  OwnerHarness h(config);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, boss_presence(object_presence::awake), kChannelOwnership);
  h.receive(2, boss_presence(object_presence::awake), kChannelOwnership);
  h.stand(1, 3);
  h.stand(2, 5);
  h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Down_Start")}, kChannelObjectSamples);
  h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Down")}, kChannelObjectSamples);
  h.clear();
  auto said = [&lines] {
    return std::count_if(lines.begin(), lines.end(), [](const std::string& line) {
      return line.starts_with("boss stun: ") && line.find("of player 1 lies in its stun") != std::string::npos &&
             line.find("(fix-kd-down-stall-0144)") != std::string::npos;
    });
  };
  SUBCASE("downed in its stun: kept to the stun's end, then asked over") {
    h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
    h.run(3 * kSecond);
    CHECK(h.asks() == 0);
    CHECK(h.session.stats().boss_kept_mid_stun > 0);
    CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
    CHECK(said() == 1);
    h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Walk")}, kChannelObjectSamples);  // up again
    h.run(kSecond);
    CHECK(h.asks() == 1);
    CHECK(said() == 1);  // (once a stun)
  }
  SUBCASE("dead in its stun: kept the same") {
    h.receive(1, PlayerStatus{0, status::dead}, kChannelSession);
    h.run(3 * kSecond);
    CHECK(h.asks() == 0);
    CHECK(said() == 1);
  }
  SUBCASE("loading in its stun: its game has no boss now: asked over at once") {
    h.receive(1, PlayerStatus{0, status::loading}, kChannelSession);
    h.run(kSecond);
    CHECK(h.asks() == 1);
    CHECK(h.session.stats().boss_kept_mid_stun == 0);
  }
  SUBCASE("paused in its stun: asked over as before") {
    h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
    h.run(10 * kSecond);
    CHECK(h.asks() == 1);
    CHECK(h.session.stats().boss_kept_mid_stun == 0);
  }
  SUBCASE("a stun that never ends is held at most boss_stun_hold_max_us") {
    h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
    h.run(10 * kSecond);
    CHECK(h.asks() == 0);
    h.run(4 * kSecond);
    CHECK(h.asks() == 1);
  }
}

TEST_CASE("fix-kd-down-stall-0144: boss_stun_hold_max_us 0 hands a stunned boss over from a downed owner at once") {
  SessionConfig config = quiet_config();
  config.boss_stun_hold_max_us = 0;
  OwnerHarness h(config);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, boss_presence(object_presence::awake), kChannelOwnership);
  h.receive(2, boss_presence(object_presence::awake), kChannelOwnership);
  h.stand(1, 3);
  h.stand(2, 5);
  h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Down")}, kChannelObjectSamples);
  h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
  h.clear();
  h.run(kSecond);
  CHECK(h.asks() == 1);
}

TEST_CASE("boss-copy-b: when a boss's owner leaves, a game that has played its intro takes it before a nearer one that has not") {
  ObjectHarness h;
  h.receive(3, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(3, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, boss_presence(object_presence::awake | object_presence::unready), kChannelOwnership);
  h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(3, ObjectSample{0, placed(7), 0, state_at(4, 6)}, kChannelObjectSamples);
  h.clear();
  h.session.disconnected(3, h.now);
  h.collect();
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
}

TEST_CASE("boss-copy-b: a late joiner's stun hands it the boss once its game says ready (its copy left pre-battle)") {
  OwnerHarness h(stun_handover(quiet_config()));
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(2, boss_presence(object_presence::awake | object_presence::unready), kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // a fight
  h.stand(1, 12);
  h.stand(2, 3);
  h.run(20 * kSecond);  // past the owner's own hit (the fight's life drop): only readiness holds it now
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);  // a stun while unready
  CHECK(messages_to<HandoverAsk>(h, 1).empty());
  // Its copy now follows the owner's fight: its game sends no unready bit.
  h.receive(2, boss_presence(object_presence::awake), kChannelOwnership);
  h.run(3 * kSecond);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(h.session.stats().boss_to_hitter == 1);
}

TEST_CASE("boss heart: the host loading a save forgets the claims (the boss fights again, player report #52)") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(2, BossHeart{0, 0, false, 16}, kChannelSession);
  CHECK(h.session.stats().boss_hearts_given == 1);
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);  // the host loaded a save from before the win
  h.clear();
  h.receive(1, BossHeart{0, 0, false, 16}, kChannelSession);  // the refight's pickup
  CHECK(only_message_to<BossHeart>(h, 2) == BossHeart{1, 0, true, 16});
  CHECK(h.session.stats().boss_hearts_given == 2);
}

TEST_CASE("boss beaten: a game's own death of a boss is told to a player who joins later, until the host loads a save") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(2, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);  // fix-spawn-grief-0144: kept from that scene
  h.clear();
  h.receive(2, BossScene{0, "InsideTheDekuTree", 0, BossSceneKind::outro_start, {1.0f, 2.0f, 3.0f}}, kChannelSession);
  CHECK(only_message_to<BossScene>(h, 1).has_value());  // relayed as before
  h.receive(2, BossScene{0, "InsideTheDekuTree", 0, BossSceneKind::outro_start, {1.0f, 2.0f, 3.0f}}, kChannelSession);
  h.clear();
  h.join(3, "Saria");  // was not there (G2, player report #241): told once, as the same player's death ended
  CHECK(messages_to<BossScene>(h, 3) ==
        std::vector<BossScene>{{2, "InsideTheDekuTree", 0, BossSceneKind::outro_end, {1.0f, 2.0f, 3.0f}}});
  h.receive(1, FlagReset{0, {flag(5, 0)}}, kChannelProgress);  // the host loaded a save from before the win
  h.clear();
  h.join(4, "Darunia");
  CHECK(messages_to<BossScene>(h, 4).empty());
}

TEST_CASE("boss beaten: a player's BOSS_ROOM defeated (maybe a guess) and the other cutscenes are never kept") {
  Harness h;
  h.join(1, "Link");
  h.receive(1, BossRoom{0, "WaterTemple", 5, BossState::defeated}, kChannelSession);  // a long event, no reading
  h.receive(1, BossScene{0, "WaterTemple", 5, BossSceneKind::intro_start, {}}, kChannelSession);
  h.receive(1, BossScene{0, "WaterTemple", 5, BossSceneKind::outro_end, {}}, kChannelSession);
  h.clear();
  h.join(2, "Zelda");
  CHECK(messages_to<BossScene>(h, 2).empty());
}

TEST_CASE("boss beaten: a new group (the session emptied) starts with no boss beaten") {
  Harness h;
  h.join(1, "Link");
  h.receive(1, BossScene{0, "DodongoCavern", 1, BossSceneKind::outro_start, {}}, kChannelSession);
  h.session.disconnected(1, h.now);
  h.clear();
  h.join(2, "Zelda");
  CHECK(messages_to<BossScene>(h, 2).empty());
}

// --- Host approval (docs/protocol.md "Host approval", issue 261) ---

namespace {

SessionConfig approving() {
  SessionConfig c;
  c.approve_joins = true;
  c.silence_timeout_us = 1'000'000'000;  // the tests move the clock by a minute; the players stay
  return c;
}

// Connects and sends HELLO (with player key `key`; 0: none) to a server that
// asks its host first; returns the JOIN_KNOCK the host was sent for it.
JoinKnock knock(Harness& h, ConnectionId id, const std::string& name, std::uint8_t key,
                ConnectionId host = 1, std::optional<std::uint32_t> address = std::nullopt) {
  h.clear();
  h.connect(id, address);
  if (key != 0) h.player_keys[id] = key_of(key);
  h.receive(id, hello_from(name), kChannelSession);
  REQUIRE(all_to<Welcome>(h, id).empty());
  REQUIRE(all_to<Refused>(h, id).empty());
  const auto to_host = all_to<JoinKnock>(h, host);
  REQUIRE(to_host.size() == 1);
  CHECK(to_host[0].nickname == name);
  // The joiner is told it waits (its game then waits that long for WELCOME).
  CHECK(all_to<JoinKnock>(h, id) == std::vector<JoinKnock>{JoinKnock{to_host[0].knock, to_host[0].wait_s, 0, name}});
  return to_host[0];
}

}  // namespace

TEST_CASE("approval: off (the default), every joiner with the password is in at once and nobody is asked") {
  Harness h;
  h.join(1, "Link");
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2));
  for (const Sent& s : h.sent) CHECK_FALSE(std::holds_alternative<JoinKnock>(s.message));
  CHECK(h.session.stats().joins_held == 0);
  // A JOIN_ALLOW then finds nothing to answer.
  h.clear();
  h.receive(1, JoinAllow{1, true, true}, kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.player_count() == 2);
}

TEST_CASE("approval: the first player hosts at once, the next one waits, not a player, and the host is asked") {
  Harness h(approving());
  CHECK(h.join(1, "Link").player_number == 1);  // nobody to ask: it hosts
  const JoinKnock k = knock(h, 2, "Riley", 2);
  CHECK(k.knock != 0);
  CHECK(k.wait_s == 600);  // 10 min: a host in a cutscene or the opening still gets to answer
  CHECK(k.flags == 0);
  CHECK(h.session.player_count() == 1);
  CHECK(h.session.stats().joins_held == 1);
  CHECK_FALSE(was_dropped(h, 2));
  // Its link is encrypted already (the password was right).
  CHECK(std::find(h.encrypted.begin(), h.encrypted.end(), ConnectionId{2}) != h.encrypted.end());
  // Nothing of it reaches the others, nor anything of theirs it.
  h.clear();
  const auto before = h.session.stats().before_welcome;
  h.receive(2, Chat{0, "let me in"}, kChannelSession);
  h.receive(1, Chat{0, "who is there?"}, kChannelSession);
  CHECK(h.to(1).empty());
  CHECK(h.to(2).empty());
  CHECK(h.session.stats().before_welcome == before + 1);
}

TEST_CASE("approval: the host lets a joiner in once, and next time (no token) it is in without asking") {
  Harness h(approving());
  h.join(1, "Link");
  const JoinKnock k = knock(h, 2, "Zelda", 2);
  h.clear();
  h.receive(1, JoinAllow{k.knock, true, false}, kChannelSession);
  const auto w = all_to<Welcome>(h, 2);
  REQUIRE(w.size() == 1);
  CHECK(w[0].player_number == 2);
  CHECK(w[0].players == std::vector<PlayerInfo>{{1, "Link"}});
  CHECK(all_to<PlayerJoined>(h, 1) == std::vector<PlayerJoined>{{2, "Zelda"}});
  CHECK(h.tokens.contains(2));  // the usual REJOIN_TOKEN
  CHECK(h.session.player_count() == 2);
  CHECK(h.session.stats().joins_allowed == 1);
  h.session.disconnected(2, h.now);
  h.collect();
  // Rows 676/685: it drops and comes back without its rejoin token (a new game, or "Zelda (2)"): no second question.
  h.clear();
  REQUIRE_FALSE(join_keyed(h, 3, "Zelda (2)", 2));
  CHECK(all_to<JoinKnock>(h, 1).empty());
  CHECK(all_to<PlayerJoined>(h, 1) == std::vector<PlayerJoined>{{2, "Zelda (2)"}});
  CHECK(h.session.stats().joins_let_in_before == 1);
  CHECK(h.session.stats().joins_held == 1);
  // The same name with another key is not the player the host let in.
  CHECK(knock(h, 4, "Zelda", 7).flags == 0);
}

TEST_CASE("approval: a let-in key that a player in has too (a copied kit, the same-PC twin) is asked about, marked") {
  Harness h(approving());
  h.join(1, "Link");
  const JoinKnock k = knock(h, 2, "Zelda", 2);
  h.receive(1, JoinAllow{k.knock, true, false}, kChannelSession);
  REQUIRE(h.session.player_count() == 2);
  CHECK(knock(h, 3, "Zelda (2)", 2).flags == 0);
  CHECK(h.session.stats().joins_let_in_before == 0);
}

TEST_CASE("approval: a kicked player is asked about again, one the host said to remember is not") {
  Harness h(approving());
  h.join(1, "Link");
  const JoinKnock k = knock(h, 2, "Zelda", 2);
  h.receive(1, JoinAllow{k.knock, true, false}, kChannelSession);
  REQUIRE(h.session.player_count() == 2);
  h.receive(1, LobbyAction{LobbyActionKind::kick, 2}, kChannelSession);
  h.collect();
  REQUIRE(h.session.player_count() == 1);
  CHECK(knock(h, 3, "Zelda", 2).flags == 0);  // not "let in before" either

  Harness r(approving());
  r.join(1, "Link");
  const JoinKnock a = knock(r, 2, "Saria", 3);
  r.receive(1, JoinAllow{a.knock, true, true}, kChannelSession);
  REQUIRE(r.session.player_count() == 2);
  r.receive(1, LobbyAction{LobbyActionKind::kick, 2}, kChannelSession);
  r.collect();
  REQUIRE(r.session.player_count() == 1);
  r.clear();
  REQUIRE_FALSE(join_keyed(r, 3, "Saria", 3));
  CHECK(all_to<JoinKnock>(r, 1).empty());
  CHECK(r.session.stats().joins_remembered == 1);
}

TEST_CASE("approval: a second knock from the same address replaces the first") {
  Harness h(approving());
  h.join(1, "Link", 0x0100007F);
  const JoinKnock first = knock(h, 2, "Riley", 2, 1, 0x0300000A);
  h.clear();
  h.connect(3, 0x0300000A);
  h.player_keys[3] = key_of(3);
  h.receive(3, hello_from("Riley"), kChannelSession);
  CHECK(all_to<Refused>(h, 2) == std::vector<Refused>{Refused{RefuseReason::not_let_in}});
  CHECK(was_dropped(h, 2));
  const auto to_host = all_to<JoinKnock>(h, 1);
  REQUIRE(to_host.size() == 2);
  CHECK(to_host[0] == JoinKnock{first.knock, 0, 0, "Riley"});  // the old question is over
  CHECK(to_host[1].knock != first.knock);
  CHECK(to_host[1].wait_s == 600);
  CHECK(h.session.stats().joins_replaced == 1);
  // Another address still knocks beside it.
  knock(h, 4, "Saria", 4, 1, 0x0400000A);
  CHECK(h.session.stats().joins_replaced == 1);
  // An answer to the old knock finds nothing; the new one lets Riley in.
  h.clear();
  h.receive(1, JoinAllow{first.knock, true, false}, kChannelSession);
  CHECK(h.session.player_count() == 1);
  h.receive(1, JoinAllow{to_host[1].knock, true, false}, kChannelSession);
  CHECK(all_to<Welcome>(h, 3).size() == 1);
}

TEST_CASE("approval: relayed knocks (all at 127.0.0.1) replace each other only with the same player key") {
  Harness h(approving());
  h.join(1, "Link", 0x0100007F);
  const JoinKnock riley = knock(h, 2, "Riley", 2, 1, 0x7F000001u);
  // Another relayed stranger: both wait.
  knock(h, 3, "Saria", 3, 1, 0x7F000001u);
  CHECK_FALSE(was_dropped(h, 2));
  CHECK(h.session.stats().joins_replaced == 0);
  // Riley's game restarted through the relay (same key): its old knock is over.
  h.clear();
  h.connect(4, 0x7F000001u);
  h.player_keys[4] = key_of(2);
  h.receive(4, hello_from("Riley"), kChannelSession);
  CHECK(all_to<Refused>(h, 2) == std::vector<Refused>{Refused{RefuseReason::not_let_in}});
  CHECK(was_dropped(h, 2));
  const auto to_host = all_to<JoinKnock>(h, 1);
  REQUIRE(to_host.size() == 2);
  CHECK(to_host[0] == JoinKnock{riley.knock, 0, 0, "Riley"});
  CHECK(h.session.stats().joins_replaced == 1);
  CHECK(h.session.stats().joins_held == 3);
}

// Rows 676/685: a restarted game (no rejoin token) takes its old place by its player key.
TEST_CASE("a restarted game takes its old place by its player key: same address, quiet 3 s") {
  Harness h;
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1, 0x0100007F));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2, 0x0200000A));
  h.now += 1'500'000;
  h.receive(1, Ping{h.now}, kChannelSession);
  // Zelda quiet 1.5 s: the same key from the same address is still a live twin.
  h.clear();
  CHECK(join_keyed(h, 9, "Zelda", 2, 0x0200000A) == Refused{RefuseReason::name_taken});
  h.now += 1'500'000;
  h.receive(1, Ping{h.now}, kChannelSession);
  // 3 s: from another address, or with another key, still refused.
  h.clear();
  CHECK(join_keyed(h, 10, "Zelda", 2, 0x0300000A) == Refused{RefuseReason::name_taken});
  h.clear();
  CHECK(join_keyed(h, 11, "Zelda", 7, 0x0200000A) == Refused{RefuseReason::name_taken});
  // Same key, same address: it takes its number.
  h.clear();
  REQUIRE_FALSE(join_keyed(h, 12, "Zelda", 2, 0x0200000A));
  CHECK(h.session.player_number(12) == std::optional<std::uint8_t>{2});
  CHECK(h.session.player_count() == 2);
  CHECK(h.session.stats().rejoined == 1);
  CHECK(h.session.stats().rejoined_by_key == 1);
  CHECK(h.session.stats().rejoin_no_token == 2);  // the 1.5 s twin and the other key (another address is not quiet)
}

TEST_CASE("seat hold: a restarted game gets its seat by name, key and address, another key does not") {
  Harness h;
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1, 0x0100007F));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2, 0x0200000A));
  h.session.disconnected(2, h.now, {}, /*drop=*/true);
  h.collect();
  h.clear();
  REQUIRE_FALSE(join_keyed(h, 3, "Zelda", 7, 0x0200000A));
  CHECK(h.session.player_number(3) == std::optional<std::uint8_t>{3});
  h.session.disconnected(3, h.now);
  h.collect();
  h.clear();
  REQUIRE_FALSE(join_keyed(h, 4, "Zelda", 2, 0x0300000A));   // the key from another PC (a copied kit)
  CHECK(h.session.player_number(4) == std::optional<std::uint8_t>{3});
  h.session.disconnected(4, h.now);
  h.collect();
  h.clear();
  REQUIRE_FALSE(join_keyed(h, 5, "zelda", 2, 0x0200000A));
  CHECK(h.session.player_number(5) == std::optional<std::uint8_t>{2});
}

TEST_CASE("a live player's key and name stay refused, and rejoin_key_stale_us 0 turns the key takeover off") {
  Harness h;
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1, 0x0100007F));
  REQUIRE_FALSE(join_keyed(h, 2, "Player", 2, 0x0100007F));  // a second game on the same PC, same coop.ini
  for (int i = 0; i < 4; ++i) {
    h.now += 1'000'000;
    h.receive(2, Ping{h.now}, kChannelSession);
  }
  h.clear();
  CHECK(join_keyed(h, 9, "Player", 2, 0x0100007F) == Refused{RefuseReason::name_taken});
  CHECK(h.session.player_number(2) == std::optional<std::uint8_t>{2});

  SessionConfig off;
  off.rejoin_key_stale_us = 0;
  Harness o(off);
  REQUIRE_FALSE(join_keyed(o, 1, "Link", 1, 0x0100007F));
  o.now += 5'000'000;
  o.clear();
  CHECK(join_keyed(o, 9, "Link", 1, 0x0100007F) == Refused{RefuseReason::name_taken});
  CHECK(o.session.stats().rejoined == 0);
}

TEST_CASE("approval: a restarted game that was let in takes its old place by its key without asking") {
  Harness h(approving());
  h.join(1, "Link", 0x0100007F);
  const JoinKnock k = knock(h, 2, "Zelda", 2, 1, 0x0200000A);
  h.receive(1, JoinAllow{k.knock, true, false}, kChannelSession);
  REQUIRE(h.session.player_count() == 2);
  h.now += 3'000'000;
  h.receive(1, Ping{h.now}, kChannelSession);
  h.clear();
  REQUIRE_FALSE(join_keyed(h, 9, "Zelda", 2, 0x0200000A));
  CHECK(all_to<JoinKnock>(h, 1).empty());
  CHECK(h.session.player_number(9) == std::optional<std::uint8_t>{2});
}

TEST_CASE("approval: the host says no: the joiner is told and closed, nobody else hears of it, and may ask again") {
  Harness h(approving());
  h.join(1, "Link");
  const JoinKnock k = knock(h, 2, "Riley", 2);
  h.clear();
  h.receive(1, JoinAllow{k.knock, false, false}, kChannelSession);
  CHECK(all_to<Refused>(h, 2) == std::vector<Refused>{Refused{RefuseReason::not_let_in}});
  CHECK(was_dropped(h, 2));
  CHECK(h.to(1).empty());
  CHECK(h.session.player_count() == 1);
  CHECK(h.session.stats().joins_denied == 1);
  // A second answer finds nothing.
  h.clear();
  h.receive(1, JoinAllow{k.knock, true, false}, kChannelSession);
  CHECK(h.to(2).empty());
  CHECK(h.session.stats().join_answers_stray == 1);
  // Not kept out: it may ask again.
  h.session.disconnected(2, h.now);
  h.collect();
  knock(h, 3, "Riley", 2);
}

TEST_CASE("approval: a joiner let in after a long wait is not timed out at once (it says nothing while it waits)") {
  // (a run: let in 46 s after its knock, it was "timed out: nothing heard for 46795 ms" at the next tick)
  SessionConfig config = approving();
  config.silence_timeout_us = 10'000'000;
  Harness h(config);
  h.join(1, "Link");
  const JoinKnock k = knock(h, 2, "Riley", 2);
  for (int i = 0; i < 6; ++i) {  // 30 s of waiting: the host is heard, the joiner is quiet (nobody pings it)
    h.now += 5'000'000;
    h.receive(1, Pong{h.now, h.now}, kChannelSession);
    h.session.tick(h.now);
    h.collect();
  }
  REQUIRE_FALSE(was_dropped(h, 2));
  h.clear();
  h.receive(1, JoinAllow{k.knock, true, false}, kChannelSession);
  REQUIRE(all_to<Welcome>(h, 2).size() == 1);
  h.now += 1'000'000;
  h.receive(1, Pong{h.now, h.now}, kChannelSession);
  h.session.tick(h.now);
  h.collect();
  CHECK_FALSE(was_dropped(h, 2));
  CHECK(h.session.player_count() == 2);
  CHECK(all_to<PlayerLeft>(h, 1).empty());
}

TEST_CASE("approval: no answer within the time turns the joiner away, and the host's question ends") {
  Harness h(approving());
  h.join(1, "Link");
  const JoinKnock k = knock(h, 2, "Riley", 2);
  h.clear();
  h.now += 599'000'000;
  h.session.tick(h.now);
  h.collect();
  CHECK(all_to<Refused>(h, 2).empty());
  CHECK(all_to<JoinKnock>(h, 1).empty());
  h.now += 1'000'000;
  h.session.tick(h.now);
  h.collect();
  CHECK(all_to<Refused>(h, 2) == std::vector<Refused>{Refused{RefuseReason::not_let_in}});
  CHECK(was_dropped(h, 2));
  CHECK(all_to<JoinKnock>(h, 1) == std::vector<JoinKnock>{JoinKnock{k.knock, 0, 0, "Riley"}});
  CHECK(h.session.stats().joins_unanswered == 1);
  // A late answer finds nothing.
  h.clear();
  h.receive(1, JoinAllow{k.knock, true, false}, kChannelSession);
  CHECK(h.to(2).empty());
  CHECK(h.session.stats().join_answers_stray == 1);
  CHECK(h.session.player_count() == 1);
}

TEST_CASE("approval: a joiner who stops waiting ends the host's question, and a late answer does nothing") {
  Harness h(approving());
  h.join(1, "Link");
  const JoinKnock k = knock(h, 2, "Riley", 2);
  h.clear();
  h.session.disconnected(2, h.now);
  h.collect();
  CHECK(all_to<JoinKnock>(h, 1) == std::vector<JoinKnock>{JoinKnock{k.knock, 0, 0, "Riley"}});
  h.clear();
  h.receive(1, JoinAllow{k.knock, true, false}, kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.player_count() == 1);
}

TEST_CASE("approval: a player the host let in with remember comes back without asking, under any name") {
  Harness h(approving());
  h.join(1, "Link");
  const JoinKnock k = knock(h, 2, "Zelda", 2);
  h.receive(1, JoinAllow{k.knock, true, true}, kChannelSession);
  REQUIRE(h.session.player_count() == 2);
  h.session.disconnected(2, h.now);
  h.collect();
  h.clear();
  REQUIRE_FALSE(join_keyed(h, 3, "Sheik", 2));  // in at once
  CHECK(all_to<JoinKnock>(h, 1).empty());
  CHECK(all_to<PlayerJoined>(h, 1) == std::vector<PlayerJoined>{{2, "Sheik"}});
  CHECK(h.session.stats().joins_remembered == 1);
  // Someone else with that player's first name and their own key is asked.
  CHECK(knock(h, 4, "Zelda", 9).flags == 0);
}

TEST_CASE("approval: a remembered key that a player in has too (a copied kit) is asked about") {
  Harness h(approving());
  h.join(1, "Link");
  const JoinKnock k = knock(h, 2, "Zelda", 2);
  h.receive(1, JoinAllow{k.knock, true, true}, kChannelSession);
  REQUIRE(h.session.player_count() == 2);
  CHECK(knock(h, 3, "Saria", 2).flags == 0);  // nor marked as the player let in before
  CHECK(h.session.stats().joins_remembered == 0);
}

TEST_CASE("approval: a player without a key is never remembered (a name is easy to take)") {
  Harness h(approving());
  h.join(1, "Link");
  const JoinKnock k = knock(h, 2, "Zelda", 0);
  h.receive(1, JoinAllow{k.knock, true, true}, kChannelSession);
  REQUIRE(h.session.player_count() == 2);
  h.session.disconnected(2, h.now);
  h.collect();
  CHECK(knock(h, 3, "Zelda", 0).flags == 0);
}

TEST_CASE("approval: no with remember keeps that player out without asking, under any name") {
  Harness h(approving());
  h.join(1, "Link");
  const JoinKnock k = knock(h, 2, "Riley", 2);
  h.receive(1, JoinAllow{k.knock, false, true}, kChannelSession);
  h.session.disconnected(2, h.now);
  h.collect();
  h.clear();
  CHECK(join_keyed(h, 3, "Sheik", 2) == Refused{RefuseReason::banned});
  CHECK(all_to<JoinKnock>(h, 1).empty());
  // Others are still asked about.
  knock(h, 4, "Saria", 4);
}

TEST_CASE("approval: only the host is asked and only the host answers") {
  Harness h(approving());
  h.join(1, "Link");
  const JoinKnock zelda = knock(h, 2, "Zelda", 2);
  h.receive(1, JoinAllow{zelda.knock, true, false}, kChannelSession);
  REQUIRE(h.session.player_count() == 2);
  const JoinKnock k = knock(h, 3, "Riley", 3);
  CHECK(all_to<JoinKnock>(h, 2).empty());
  h.clear();
  h.receive(2, JoinAllow{k.knock, true, true}, kChannelSession);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().join_answers_stray == 1);
  CHECK(h.session.player_count() == 2);
  // The host's answer still counts.
  h.receive(1, JoinAllow{k.knock, true, false}, kChannelSession);
  CHECK(all_to<Welcome>(h, 3).size() == 1);
  CHECK(h.session.player_count() == 3);
}

TEST_CASE("approval: when the host leaves, every joiner still waiting is turned away") {
  Harness h(approving());
  h.join(1, "Link");
  const JoinKnock zelda = knock(h, 2, "Zelda", 2);
  h.receive(1, JoinAllow{zelda.knock, true, false}, kChannelSession);
  REQUIRE(h.session.player_count() == 2);
  knock(h, 3, "Saria", 3);
  knock(h, 4, "Impa", 4);
  h.clear();
  h.session.disconnected(1, h.now);
  h.collect();
  for (const ConnectionId id : {ConnectionId{3}, ConnectionId{4}}) {
    CHECK(all_to<Refused>(h, id) == std::vector<Refused>{Refused{RefuseReason::not_let_in}});
    CHECK(was_dropped(h, id));
  }
  CHECK(h.session.stats().joins_unanswered == 2);
  REQUIRE(h.session.host().has_value());
  CHECK(*h.session.host() == 2);  // Zelda hosts now
  CHECK(h.session.player_count() == 1);
  // The next joiner asks the new host.
  knock(h, 5, "Mido", 5, 2);
}

TEST_CASE("approval: the checks run again when the host says yes (the server filled up meanwhile)") {
  SessionConfig config = approving();
  config.max_players = 2;
  Harness h(config);
  h.join(1, "Link");
  const JoinKnock a = knock(h, 2, "Zelda", 2);
  const JoinKnock b = knock(h, 3, "Saria", 3);
  h.receive(1, JoinAllow{a.knock, true, false}, kChannelSession);
  REQUIRE(h.session.player_count() == 2);
  h.clear();
  h.receive(1, JoinAllow{b.knock, true, false}, kChannelSession);
  CHECK(all_to<Refused>(h, 3) == std::vector<Refused>{Refused{RefuseReason::server_full}});
  CHECK(h.session.player_count() == 2);
}

TEST_CASE("approval: at most max_held_joins wait at once, and one more is told the server is full") {
  SessionConfig config = approving();
  config.max_held_joins = 2;
  Harness h(config);
  h.join(1, "Link");
  knock(h, 2, "Zelda", 2);
  knock(h, 3, "Saria", 3);
  h.clear();
  h.connect(4);
  h.receive(4, hello_from("Impa"), kChannelSession);
  CHECK(all_to<Refused>(h, 4) == std::vector<Refused>{Refused{RefuseReason::server_full}});
  CHECK(all_to<JoinKnock>(h, 1).empty());
  CHECK(h.session.stats().joins_held == 2);
}

TEST_CASE("approval: a rejoin that shows its token takes its place without asking") {
  Harness h(approving());
  h.join(1, "Link", kHomePc);
  const JoinKnock k = knock(h, 2, "Zelda", 2, 1, kOtherPc);
  h.receive(1, JoinAllow{k.knock, true, false}, kChannelSession);
  REQUIRE(h.session.player_count() == 2);
  // Zelda's game lost its connection; Link talks on.
  h.now += 1'000'000;
  h.receive(1, Ping{h.now}, kChannelSession);
  h.player_keys[9] = key_of(2);
  const auto msgs = rejoin_on(h, 9, "Zelda", kOtherPc, token_of(h, 2));
  REQUIRE_FALSE(msgs.empty());
  CHECK(std::holds_alternative<Welcome>(msgs[0].message));
  CHECK(all_to<JoinKnock>(h, 1).empty());
  CHECK(h.session.player_count() == 2);
}

// Dropped (its first token kept with the old password), back in without that token, then taken out: the first token must
// not be a way around the new password.
TEST_CASE("half join: a player who dropped, came back without its token and was kicked has no old password left") {
  for (const bool renamed : {false, true}) {       // back by its player key, or as someone new from the same address
    for (const bool changed_first : {false, true}) {   // the password changed before the kick, or after it
      CAPTURE(renamed);
      CAPTURE(changed_first);
      Harness h(kokiri_password());
      if (!renamed) h.player_keys[2] = h.player_keys[9] = key_of(0x22);
      REQUIRE(got_welcome(password_join(h, 1, "Link", "kokiri", std::nullopt, kOtherPc)));
      REQUIRE(got_welcome(password_join(h, 2, "Zelda", "kokiri", std::nullopt, kHomePc)));
      const RejoinTokenBytes first = token_of(h, 2);
      h.session.disconnected(2, h.now, {}, /*drop=*/true);
      if (changed_first) h.session.set_join_password("deku-tree");
      REQUIRE(got_welcome(password_join(h, 9, renamed ? "Ganon" : "Zelda", changed_first ? "deku-tree" : "kokiri",
                                        std::nullopt, kHomePc)));
      h.receive(1, LobbyAction{LobbyActionKind::kick, *h.session.player_number(9)}, kChannelSession);
      REQUIRE(h.session.player_count() == 1);
      if (!changed_first) h.session.set_join_password("deku-tree");
      CHECK(refused_reason(password_join(h, 10, "Zelda", "kokiri", first, kHomePc)) == RefuseReason::bad_password);
      CHECK(h.session.old_password_count() == 1);   // (Link's)
    }
  }
}

TEST_CASE("half join: someone else behind the same router who leaves costs a dropped player nothing") {
  Harness h(kokiri_password());
  REQUIRE(got_welcome(password_join(h, 1, "Link", "kokiri", std::nullopt, kOtherPc)));
  REQUIRE(got_welcome(password_join(h, 2, "Zelda", "kokiri", std::nullopt, kHomePc)));
  const RejoinTokenBytes first = token_of(h, 2);
  REQUIRE(got_welcome(password_join(h, 3, "Saria", "kokiri", std::nullopt, kHomePc)));
  h.session.disconnected(2, h.now, {}, /*drop=*/true);
  h.session.disconnected(3, h.now);
  h.session.set_join_password("deku-tree");
  REQUIRE(got_welcome(password_join(h, 9, "Zelda", "kokiri", first, kHomePc)));
}

// fix-rejoin-token-half-join-0153: its new token carries the old password on, also when the host was asked first.
TEST_CASE("approval: a rejoin with the old join password that the host lets in keeps that password for the next drop") {
  SessionConfig config = approving();
  config.join_password = "kokiri";
  Harness h(config);
  REQUIRE(got_welcome(password_join(h, 1, "Link", "kokiri", std::nullopt, kHomePc)));
  password_join(h, 2, "Zelda", "kokiri", std::nullopt, kOtherPc);
  h.receive(1, JoinAllow{all_to<JoinKnock>(h, 1).back().knock, true, false}, kChannelSession);
  REQUIRE(h.session.player_count() == 2);
  h.session.set_join_password("deku-tree");
  // Gone from the list and without a player key: the host is asked at each return.
  for (const ConnectionId id : {2u, 9u}) {
    CAPTURE(id);
    got_in(h, id);
    h.session.disconnected(id, h.now, {}, /*drop=*/true);
    password_join(h, id + 7, "Zelda", "kokiri", token_of(h, id), kOtherPc);
    REQUIRE(all_to<JoinKnock>(h, 1).size() == 1);
    h.receive(1, JoinAllow{all_to<JoinKnock>(h, 1).back().knock, true, false}, kChannelSession);
    CHECK(h.session.player_number(id + 7) == std::optional<std::uint8_t>{2});
  }
  CHECK(h.session.stats().bad_password == 0);
}

// Native puppets phase 2: a bomb changes hands (docs/native-puppets.md "Lift a
// bomb, and stash it", docs/protocol.md "Bomb hand-over").
namespace {

const ObjectId kBomb{ObjectKind::made, 1, 77};

ObjectState lit_bomb_at(float x, float fuse_left) {
  ObjectState s;
  s.time.server_time_us = 5;
  s.position = Vec3{x, 0, 0};
  s.fuse = fuse_left;
  return s;
}

// Players 1 to 3 in the Graveyard (their Links' places known), all sharing
// bombs; player 1's bomb lies there, lit with 3 s left.
struct BombHarness : ObjectHarness {
  BombHarness() {
    for (ConnectionId id = 1; id <= 3; ++id) {
      receive(id, present_in("Graveyard", {}), kChannelOwnership);
      receive(id, sample_at("Graveyard", Vec3{4, 0, 0}), kChannelPlayerSamples);
      receive(id, BombShare{true}, kChannelOwnership);
    }
    receive(1, ObjectSpawn{0, kBomb, "Item_Bomb", object_spawn::projectile, lit_bomb_at(4, 3.0f)},
            kChannelOwnership);
    clear();
  }
};

}  // namespace

TEST_CASE("bomb take: two lifts at once, the first gets it with the fuse left, the second is refused") {
  BombHarness h;
  h.receive(2, BombTake{kBomb, 0}, kChannelOwnership);
  h.receive(3, BombTake{kBomb, 0}, kChannelOwnership);
  // Only the owner is asked, for player 2.
  const auto asks = messages_to<HandoverAsk>(h, 1);
  REQUIRE(asks.size() == 1);
  CHECK(asks[0] == HandoverAsk{kBomb, 0, 2});
  const auto refused = messages_to<BombAnswer>(h, 3);
  REQUIRE(refused.size() == 1);
  CHECK(refused[0] == BombAnswer{kBomb, 0, BombRefusal::busy});
  CHECK(messages_to<BombAnswer>(h, 2).empty());
  CHECK(h.session.stats().bomb_takes == 1);

  // The owner answers with its fuse now: player 2 gets it, epoch 1.
  h.clear();
  h.receive(1, HandoverState{0, kBomb, 0, lit_bomb_at(4.5f, 2.25f)}, kChannelOwnership);
  CHECK(h.session.object_owner(kBomb) == owned(2, 1));
  const auto handed = messages_to<HandoverState>(h, 2);
  REQUIRE(handed.size() == 1);
  CHECK(handed[0].epoch == 1);
  CHECK(handed[0].player_number == 1);
  REQUIRE(handed[0].state.fuse);
  CHECK(*handed[0].state.fuse == doctest::Approx(2.25f));
  // Everyone in the scene hears the new owner (the old owner's bomb is a copy now).
  for (ConnectionId id = 1; id <= 3; ++id) {
    const auto owners = messages_to<ObjectOwner>(h, id);
    REQUIRE(owners.size() == 1);
    CHECK(owners[0].owner == 2);
    CHECK(owners[0].epoch == 1);
  }
  // Player 3 tries again with the old epoch: stale.
  h.clear();
  h.receive(3, BombTake{kBomb, 0}, kChannelOwnership);
  const auto stale = messages_to<BombAnswer>(h, 3);
  REQUIRE(stale.size() == 1);
  CHECK(stale[0].refusal == BombRefusal::stale);
}

TEST_CASE("bomb take: one explosion: the old owner's late explode is refused, the new owner's reaches every game once") {
  BombHarness h;
  h.receive(2, BombTake{kBomb, 0}, kChannelOwnership);
  h.receive(1, HandoverState{0, kBomb, 0, lit_bomb_at(4, 1.0f)}, kChannelOwnership);
  h.clear();
  // The old owner's game: its own bomb's AI went off before it heard (epoch 0).
  h.receive(1, ObjectRemove{0, kBomb, 0, RemoveReason::exploded, {4, 0, 0}}, kChannelOwnership);
  CHECK(h.sent.empty());
  // Its old samples are refused too.
  h.receive(1, ObjectSample{0, kBomb, 0, lit_bomb_at(4, 0.5f)}, kChannelObjectSamples);
  CHECK(h.sent.empty());
  // The new owner's explosion, at its hands.
  h.receive(2, ObjectRemove{0, kBomb, 1, RemoveReason::exploded, {9, 1, 0}}, kChannelOwnership);
  for (ConnectionId id : {ConnectionId{1}, ConnectionId{3}}) {
    const auto removes = messages_to<ObjectRemove>(h, id);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0] == ObjectRemove{2, kBomb, 1, RemoveReason::exploded, {9, 1, 0}});
  }
  CHECK(messages_to<ObjectRemove>(h, 2).empty());
  CHECK(h.session.object_count() == 0);
  // Nothing more can explode it.
  h.clear();
  h.receive(2, ObjectRemove{0, kBomb, 1, RemoveReason::exploded, {9, 1, 0}}, kChannelOwnership);
  CHECK(h.sent.empty());
}

TEST_CASE("bomb take: a stash is the new owner's picked-up remove: gone in every game, no explosion") {
  BombHarness h;
  h.receive(2, BombTake{kBomb, 0}, kChannelOwnership);
  ObjectState unlit;
  unlit.time.server_time_us = 5;
  unlit.position = Vec3{4, 0, 0};
  h.receive(1, HandoverState{0, kBomb, 0, unlit}, kChannelOwnership);
  REQUIRE(h.session.object_owner(kBomb) == owned(2, 1));
  h.clear();
  h.receive(2, ObjectRemove{0, kBomb, 1, RemoveReason::picked_up, {4, 1, 0}}, kChannelOwnership);
  for (ConnectionId id : {ConnectionId{1}, ConnectionId{3}}) {
    const auto removes = messages_to<ObjectRemove>(h, id);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].reason == RemoveReason::picked_up);
  }
  CHECK(h.session.object_count() == 0);
}

TEST_CASE("bomb take: an owner that does not answer keeps its bomb, and the asker is told") {
  BombHarness h;
  h.receive(2, BombTake{kBomb, 0}, kChannelOwnership);
  h.clear();
  h.now += 600'000;  // past handover_answer_us
  h.session.tick(h.now);
  h.collect();
  CHECK(h.session.object_owner(kBomb) == owned(1, 0));
  const auto refused = messages_to<BombAnswer>(h, 2);
  REQUIRE(refused.size() == 1);
  CHECK(refused[0] == BombAnswer{kBomb, 0, BombRefusal::kept});
  CHECK(messages_to<HandoverState>(h, 2).empty());
  // The next lift may ask again.
  h.clear();
  h.receive(3, BombTake{kBomb, 0}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 1).size() == 1);
}

TEST_CASE("bomb take: refused for what is not another player's bomb here, or an owner that does not share") {
  BombHarness h;
  // Its own bomb.
  h.receive(1, BombTake{kBomb, 0}, kChannelOwnership);
  REQUIRE(messages_to<BombAnswer>(h, 1).size() == 1);
  CHECK(messages_to<BombAnswer>(h, 1)[0].refusal == BombRefusal::not_a_bomb);
  // Unknown, and a made arrow.
  const ObjectId arrow{ObjectKind::made, 1, 78};
  h.receive(1, ObjectSpawn{0, arrow, "NormalArrow", object_spawn::projectile, state_at(1, 1)},
            kChannelOwnership);
  h.clear();
  h.receive(2, BombTake{ObjectId{ObjectKind::made, 3, 9}, 0}, kChannelOwnership);
  h.receive(2, BombTake{arrow, 0}, kChannelOwnership);
  const auto refused = messages_to<BombAnswer>(h, 2);
  REQUIRE(refused.size() == 2);
  CHECK(refused[0].refusal == BombRefusal::not_a_bomb);
  CHECK(refused[1].refusal == BombRefusal::not_a_bomb);
  CHECK(messages_to<HandoverAsk>(h, 1).empty());
  // An owner whose game has the hand-over off keeps it at once.
  h.clear();
  h.receive(1, BombShare{false}, kChannelOwnership);
  h.receive(2, BombTake{kBomb, 0}, kChannelOwnership);
  REQUIRE(messages_to<BombAnswer>(h, 2).size() == 1);
  CHECK(messages_to<BombAnswer>(h, 2)[0].refusal == BombRefusal::kept);
  CHECK(messages_to<HandoverAsk>(h, 1).empty());
  // Another scene.
  h.receive(1, BombShare{true}, kChannelOwnership);
  h.receive(3, present_in("Kakariko", {}), kChannelOwnership);
  h.clear();
  h.receive(3, BombTake{kBomb, 0}, kChannelOwnership);
  REQUIRE(messages_to<BombAnswer>(h, 3).size() == 1);
  CHECK(messages_to<BombAnswer>(h, 3)[0].refusal == BombRefusal::not_a_bomb);
}

TEST_CASE("bomb take: refused while the taker's own place is not known there") {
  ObjectHarness h;
  for (ConnectionId id = 1; id <= 2; ++id) {
    h.receive(id, present_in("Graveyard", {}), kChannelOwnership);
    h.receive(id, BombShare{true}, kChannelOwnership);
  }
  h.receive(1, ObjectSpawn{0, kBomb, "Item_Bomb", object_spawn::projectile, lit_bomb_at(4, 3.0f)},
            kChannelOwnership);
  h.clear();
  // The scene, but no PLAYER_SAMPLE position yet: no ask to the owner.
  h.receive(2, BombTake{kBomb, 0}, kChannelOwnership);
  REQUIRE(messages_to<BombAnswer>(h, 2).size() == 1);
  CHECK(messages_to<BombAnswer>(h, 2)[0].refusal == BombRefusal::not_a_bomb);
  CHECK(messages_to<HandoverAsk>(h, 1).empty());
  // Its position known (a fresh PLAYER_SAMPLE there): the owner is asked.
  h.receive(2, sample_at("Graveyard", Vec3{4, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(2, BombTake{kBomb, 0}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 1).size() == 1);
}

TEST_CASE("bomb take: the owner leaves mid-fuse: a sharing game goes on with the fuse, so it still goes off once") {
  BombHarness h;
  // Player 2 took it; then player 2 leaves while it burns.
  h.receive(2, BombTake{kBomb, 0}, kChannelOwnership);
  h.receive(1, HandoverState{0, kBomb, 0, lit_bomb_at(4, 2.0f)}, kChannelOwnership);
  h.receive(2, ObjectSample{0, kBomb, 1, lit_bomb_at(6, 1.5f)}, kChannelObjectSamples);
  h.clear();
  h.session.disconnected(2, h.now);
  h.collect();
  // The lowest sharing player left in the scene (1) gets it with the fuse left.
  CHECK(h.session.object_owner(kBomb) == owned(1, 2));
  const auto handed = messages_to<HandoverState>(h, 1);
  REQUIRE(handed.size() == 1);
  REQUIRE(handed[0].state.fuse);
  CHECK(*handed[0].state.fuse == doctest::Approx(1.5f));
  CHECK(messages_to<ObjectRemove>(h, 1).empty());
  CHECK(messages_to<ObjectRemove>(h, 3).empty());
  CHECK(h.session.stats().bomb_handed_on == 1);
  // Its explosion reaches player 3 once.
  h.clear();
  h.receive(1, ObjectRemove{0, kBomb, 2, RemoveReason::exploded, {6, 0, 0}}, kChannelOwnership);
  CHECK(messages_to<ObjectRemove>(h, 3).size() == 1);
}

TEST_CASE("bomb take: with nobody sharing, an owner who leaves takes its bomb away as before") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {}), kChannelOwnership);
  h.receive(1, ObjectSpawn{0, kBomb, "Item_Bomb", object_spawn::projectile, lit_bomb_at(4, 3.0f)},
            kChannelOwnership);
  h.clear();
  h.session.disconnected(1, h.now);
  h.collect();
  const auto removes = messages_to<ObjectRemove>(h, 2);
  REQUIRE(removes.size() == 1);
  CHECK(removes[0].reason == RemoveReason::gone);
  CHECK(h.session.object_count() == 0);
  CHECK(h.session.stats().bomb_handed_on == 0);
}

namespace {
ObjectState held_move(const std::string& animation, std::int32_t life) {
  ObjectState s = state_at(0, life);
  s.animation = Animation{animation, 1.0f, 1.0f};
  s.state = object_state::in_fight;
  return s;
}
}  // namespace

TEST_CASE("row 149: a boss stuck in one move frees its fight lock, a new move or a hit locks it again") {
  SessionConfig config = quiet_config();
  config.boss_near_hold_us = 0;
  OwnerHarness h(config);
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  const auto sample_for = [&](std::uint64_t us, const std::string& animation, std::int32_t life) {
    for (std::uint64_t t = 0; t < us; t += kSecond) {
      h.receive(1, ObjectSample{0, placed(7), 0, held_move(animation, life)}, kChannelObjectSamples);
      h.run(kSecond);
    }
  };
  // King Dodongo's roll, held: its samples say "in fight" every time, its life stays.
  sample_for(config.boss_stall_us - 2 * kSecond, "Rolling_Loop", 24);
  CHECK(h.session.object_in_fight(placed(7), h.now));
  CHECK(h.session.stats().boss_stalled == 0);
  sample_for(4 * kSecond, "Rolling_Loop", 24);
  CHECK(h.session.stats().boss_stalled == 1);
  CHECK_FALSE(h.session.object_in_fight(placed(7), h.now));  // its own samples no longer renew it
  // A new move: its fight counts again.
  sample_for(2 * kSecond, "Rolling_End", 24);
  CHECK(h.session.object_in_fight(placed(7), h.now));
  // Held again, then a hit that takes life: the same.
  sample_for(config.boss_stall_us + 2 * kSecond, "Wait", 24);
  CHECK(h.session.stats().boss_stalled == 2);
  CHECK_FALSE(h.session.object_in_fight(placed(7), h.now));
  sample_for(kSecond, "Wait", 20);
  CHECK(h.session.object_in_fight(placed(7), h.now));
}

TEST_CASE("fix-deadhand-wait-stall-0141: a boss in a wait its AI chose keeps its fight lock, an attack held still stalls") {
  SessionConfig config = quiet_config();
  config.boss_near_hold_us = 0;
  for (const bool attacking : {false, true}) {
    CAPTURE(attacking);
    OwnerHarness h(config);
    h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
    h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    for (std::uint64_t t = 0; t < 2 * config.boss_stall_us; t += kSecond) {
      ObjectState s = held_move("Wait_UnderGround", 45);
      s.state = static_cast<std::uint8_t>(object_state::in_fight | object_state::attack_read |
                                          (attacking ? object_state::attacking : 0));
      h.receive(1, ObjectSample{0, placed(7), 0, s}, kChannelObjectSamples);
      h.run(kSecond);
    }
    CHECK(h.session.stats().boss_stalled == (attacking ? 1u : 0u));
  }
}

TEST_CASE("row 189: a boss waiting for its fight never stalls: asleep, or owned by a game that has not begun it") {
  SessionConfig config = quiet_config();
  config.boss_near_hold_us = 0;
  struct Wait {
    const char* animation;
    bool owner_unready;
  };
  // Gohma asleep before anyone came in, and her ceiling wait in a game whose intro has not played (the server's
  // last resort: no game is ready). Her ceiling wait in a ready owner's game is a fight move: judged (row 149).
  for (const Wait wait : {Wait{"Sleep", false}, Wait{"Sleep", true}, Wait{"Pre_Battle_Ceiling_Wait", true}}) {
    CAPTURE(std::string(wait.animation));
    CAPTURE(wait.owner_unready);
    OwnerHarness h(config);
    h.receive(1, wait.owner_unready ? boss_presence(object_presence::unready) : present_in("Field", {placed(7)}),
              kChannelOwnership);
    h.receive(2, boss_presence(object_presence::unready), kChannelOwnership);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    for (std::uint64_t t = 0; t < 2 * config.boss_stall_us; t += kSecond) {
      h.receive(1, ObjectSample{0, placed(7), 0, held_move(wait.animation, 21)}, kChannelObjectSamples);
      h.run(kSecond);
    }
    CHECK(h.session.stats().boss_stalled == 0);
  }
  OwnerHarness h(config);
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  for (std::uint64_t t = 0; t < config.boss_stall_us + 2 * kSecond; t += kSecond) {
    h.receive(1, ObjectSample{0, placed(7), 0, held_move("Pre_Battle_Ceiling_Wait", 21)}, kChannelObjectSamples);
    h.run(kSecond);
  }
  CHECK(h.session.stats().boss_stalled == 1);
}

TEST_CASE("row 303: a boss in its pre-battle wait goes to the player whose copy claims it, in a fight or not") {
  SessionConfig config = quiet_config();
  OwnerHarness h(config);
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 8);
  h.stand(2, 13);
  const auto owner_samples = [&](std::uint64_t us, const std::string& animation, std::int32_t life) {
    for (std::uint64_t t = 0; t < us; t += 250'000) {
      h.receive(1, ObjectSample{0, placed(7), 0, held_move(animation, life)}, kChannelObjectSamples);
      h.run(250'000);
    }
  };
  // Gohma on the ceiling in player 1's game (in a fight: its samples say so), nobody claims her: she stays.
  h.clear();
  owner_samples(2 * kSecond, "Pre_Battle_Ceiling_Wait", 21);
  CHECK(h.asks() == 0);
  // Player 2 stands under her and its copy claims her (targeting): asked over once the claim is held, well before
  // the stall rule's boss_stall_us.
  h.receive(2, boss_presence(object_presence::awake | object_presence::targeting), kChannelOwnership);
  owner_samples(config.handover_chased_us + kSecond, "Pre_Battle_Ceiling_Wait", 21);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(h.session.stats().boss_to_finder == 1);
  CHECK(h.session.stats().boss_stalled == 0);
}

TEST_CASE("row 303: no finder hand-over out of the pre-battle wait, nor to an unready game once her fight runs") {
  SessionConfig config = quiet_config();
  struct Case {
    const char* animation;
    std::int32_t life;
    bool finder_unready;
  };
  // Her fight moves (a claim in a fight is no hand-over), her pre-battle wait at life 0 (her finish), and an unready
  // claimer while her fight runs (boss-copy-b). An unready finder in her pre-battle wait is handed her
  // (design-boss-softlocks-0144 4a, next test): her find is its intro.
  for (const Case c : {Case{"CeilingMove", 21, false}, Case{"Walk", 21, false}, Case{"Pre_Battle_Ceiling_Wait", 0, false},
                       Case{"CeilingMove", 21, true}, Case{"Walk", 21, true}}) {
    CAPTURE(std::string(c.animation));
    CAPTURE(c.life);
    CAPTURE(c.finder_unready);
    OwnerHarness h(config);
    h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
    h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.stand(1, 8);
    h.stand(2, 13);
    const std::uint8_t unready = c.finder_unready ? object_presence::unready : std::uint8_t{0};
    h.receive(2, boss_presence(static_cast<std::uint8_t>(object_presence::awake | object_presence::targeting | unready)),
              kChannelOwnership);
    h.clear();
    for (std::uint64_t t = 0; t < config.handover_chased_us + 2 * kSecond; t += 250'000) {
      h.receive(1, ObjectSample{0, placed(7), 0, held_move(c.animation, c.life)}, kChannelObjectSamples);
      h.run(250'000);
    }
    CHECK(h.session.stats().boss_to_finder == 0);
    CHECK(messages_to<HandoverAsk>(h, 1).empty());
  }
}

TEST_CASE("design-boss-softlocks-0144 4a: Gohma waiting on the ceiling goes to the player who looks up at her, its intro "
          "not played yet, and stays through that intro") {
  SessionConfig config = quiet_config();
  // The state the server really sees (bubba 005253 longshot_log 10026): every game is unready on entering her room
  // ('its intro is not played here (Dm_Deku_BossIn)'), ready only after the intro her find starts. Her owner's game
  // too, or (a late owner) ready already.
  for (const bool owner_unready : {true, false}) {
    CAPTURE(owner_unready);
    OwnerHarness h(config);
    const std::uint8_t owner_flags = owner_unready ? object_presence::unready : std::uint8_t{0};
    h.receive(1, boss_presence(static_cast<std::uint8_t>(object_presence::awake | owner_flags)), kChannelOwnership);
    h.receive(2, boss_presence(static_cast<std::uint8_t>(object_presence::awake | object_presence::unready)),
              kChannelOwnership);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.stand(1, 8);
    h.stand(2, 13);
    const auto samples = [&](ConnectionId from, std::uint16_t epoch, std::uint64_t us, const ObjectState& s) {
      for (std::uint64_t t = 0; t < us; t += 250'000) {
        h.receive(from, ObjectSample{0, placed(7), epoch, s}, kChannelObjectSamples);
        h.run(250'000);
      }
    };
    const ObjectState wait = held_move("Pre_Battle_Ceiling_Wait", 21);
    // Nobody looks up: she stays with her owner.
    h.clear();
    samples(1, 0, 2 * kSecond, wait);
    CHECK(h.asks() == 0);
    // Player 2 looks up under her: its copy claims her (targeting), its game still unready. Before: refused for good.
    h.receive(2, boss_presence(static_cast<std::uint8_t>(object_presence::awake | object_presence::targeting |
                                                         object_presence::unready)),
              kChannelOwnership);
    samples(1, 0, config.handover_chased_us + kSecond, wait);
    REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    CHECK(h.session.stats().boss_to_finder == 1);
    CHECK(h.session.stats().boss_to_ready == 0);
    h.receive(1, HandoverState{0, placed(7), 0, wait}, kChannelOwnership);
    REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
    // Its game's AI finds its Link and plays her intro (C01), still unready; player 1 now stands nearer. Not asked
    // back: not by the unready rule (player 1 ready), nor a nearer player.
    h.clear();
    h.stand(1, 3);
    h.stand(2, 30);
    ObjectState intro = state_at(0, 12);
    intro.animation = Animation{"C01-Enemy_DungeonBoss_Gohma-A-0", 1.0f, 1.0f};
    samples(2, 1, 10 * kSecond, intro);
    CHECK(messages_to<HandoverAsk>(h, 2).empty());
    CHECK(h.session.stats().boss_to_finder == 1);  // once
    CHECK(h.session.stats().boss_to_ready == 0);
    CHECK(h.session.stats().boss_kept_for_finder > 0);
  }
}

TEST_CASE("design-boss-softlocks-0144 4a: a finder whose intro never ends gives her to a ready game after "
          "boss_finder_intro_us") {
  SessionConfig config = quiet_config();
  config.boss_finder_intro_us = 5 * kSecond;
  OwnerHarness h(config);
  h.receive(1, boss_presence(object_presence::awake), kChannelOwnership);  // her owner's game is ready
  h.receive(2, boss_presence(static_cast<std::uint8_t>(object_presence::awake | object_presence::targeting |
                                                       object_presence::unready)),
            kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 8);
  h.stand(2, 13);
  const ObjectState wait = held_move("Pre_Battle_Ceiling_Wait", 21);
  h.clear();
  for (std::uint64_t t = 0; t < config.handover_chased_us + kSecond; t += 250'000) {
    h.receive(1, ObjectSample{0, placed(7), 0, wait}, kChannelObjectSamples);
    h.run(250'000);
  }
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  h.receive(1, HandoverState{0, placed(7), 0, wait}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.receive(2, boss_presence(object_presence::awake | object_presence::unready), kChannelOwnership);
  h.clear();
  ObjectState intro = state_at(0, 12);
  intro.animation = Animation{"C01-Enemy_DungeonBoss_Gohma-A-0", 1.0f, 1.0f};
  for (std::uint64_t t = 0; t < 3 * kSecond; t += 250'000) {  // about 4 s since the ask: kept
    h.receive(2, ObjectSample{0, placed(7), 1, intro}, kChannelObjectSamples);
    h.run(250'000);
  }
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  for (std::uint64_t t = 0; t < 3 * kSecond; t += 250'000) {  // past 5 s: to the ready game
    h.receive(2, ObjectSample{0, placed(7), 1, intro}, kChannelObjectSamples);
    h.run(250'000);
  }
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(7), 1, 1}});
  CHECK(h.session.stats().boss_to_ready == 1);
}

TEST_CASE("fix-gohma-intro-twice-0152: a boss taken from an unready owner does not go back while her new owner plays her "
          "Appear, at most boss_finder_intro_us") {
  SessionConfig config = quiet_config();
  config.boss_finder_intro_us = 10 * kSecond;
  OwnerHarness h(config);
  // Player 1's game plays Gohma's Appear (unready); player 2's is ready (it skipped its own, or runs v0.15.1).
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, boss_presence(object_presence::awake | object_presence::unready), kChannelOwnership);
  h.receive(2, boss_presence(object_presence::awake), kChannelOwnership);
  h.stand(1, 3);
  h.stand(2, 5);
  h.clear();
  h.run(250'000);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  ObjectState appear = state_at(0, 12);
  appear.animation = Animation{"C03-Enemy_DungeonBoss_Gohma-A-0", 1.0f, 1.0f};
  h.receive(1, HandoverState{0, placed(7), 0, appear}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  // Player 2's game plays the Appear now; player 1's ended (ready).
  h.receive(2, boss_presence(object_presence::awake | object_presence::unready), kChannelOwnership);
  h.receive(1, boss_presence(object_presence::awake), kChannelOwnership);
  h.clear();
  for (std::uint64_t t = 0; t < 8 * kSecond; t += 250'000) {
    h.receive(2, ObjectSample{0, placed(7), 1, appear}, kChannelObjectSamples);
    h.run(250'000);
  }
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  CHECK(h.session.stats().boss_kept_in_event > 0);
  // An Appear that never ends there holds nobody for ever: to the ready game after the limit.
  for (std::uint64_t t = 0; t < 3 * kSecond; t += 250'000) {
    h.receive(2, ObjectSample{0, placed(7), 1, appear}, kChannelObjectSamples);
    h.run(250'000);
  }
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(7), 1, 1}});
}

TEST_CASE("issue 150: a boss in its owner's intro, and just after it, is not asked away by a chase or a nearer player") {
  SessionConfig config = quiet_config();
  // lane-2 NEXT2-47: player 1's Link found Gohma and its game plays her intro (C01..C03, out of a fight: her
  // ceiling wait had stalled); player 2 stands nearer and its copy claims her. Before: 'a copy chased its own
  // player' took her mid-intro, and the new owner's AI sent her back to her ceiling wait in every game.
  OwnerHarness h(config);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 40);
  h.stand(2, 3);
  h.clear();
  ObjectState intro = state_at(0, 12);  // no fight state, no hit: her intro is no fight move
  intro.animation = Animation{"C01-Enemy_DungeonBoss_Gohma-A-0", 1.0f, 1.0f};
  h.receive(1, ObjectSample{0, placed(7), 0, intro}, kChannelObjectSamples);
  h.receive(2, boss_presence(object_presence::awake | object_presence::targeting), kChannelOwnership);
  for (std::uint64_t t = 0; t < 10 * kSecond; t += 250'000) {
    h.receive(1, ObjectSample{0, placed(7), 0, intro}, kChannelObjectSamples);
    h.run(250'000);
  }
  CHECK(h.asks() == 0);
  CHECK(h.session.stats().handover_chased == 0);
  CHECK(h.session.stats().boss_kept_in_event > 0);
  // Her intro ended (her fight's first move, no fight state yet). Lane-2 NEXT2-54: the chase rule took her at once,
  // to a game whose copy had run its own AI through the event (still in her ceiling wait): its AI chose again from
  // there, both games played her find event again and her first attack came after the 40 s watch. She stays with
  // the owner whose game began her fight for boss_after_event_hold_us; then the chase rule applies again.
  intro.animation = Animation{"Walk_Start", 1.0f, 1.0f};
  for (std::uint64_t t = 0; t + 250'000 < config.boss_after_event_hold_us; t += 250'000) {
    h.receive(1, ObjectSample{0, placed(7), 0, intro}, kChannelObjectSamples);
    h.run(250'000);
  }
  CHECK(h.asks() == 0);
  CHECK(h.session.stats().boss_kept_after_event > 0);
  h.receive(1, ObjectSample{0, placed(7), 0, intro}, kChannelObjectSamples);
  h.run(2 * 250'000);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
}

TEST_CASE("issue 150: the hold after an owner's event ends when another game takes the boss") {
  // Its event's owner dies in the hold: the boss goes on (unfit wins), and the new owner keeps no hold of the old
  // owner's event (a third player's chase is heard after the usual cooldown, not 15 s after the old owner's event).
  SessionConfig config = quiet_config();
  OwnerHarness h(config);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 40);
  h.stand(2, 30);
  ObjectState s = state_at(0, 12);
  s.animation = Animation{"C01-Enemy_DungeonBoss_Gohma-A-0", 1.0f, 1.0f};
  for (int i = 0; i < 8; ++i) {
    h.receive(1, ObjectSample{0, placed(7), 0, s}, kChannelObjectSamples);
    h.run(250'000);
  }
  s.animation = Animation{"Walk_Start", 1.0f, 1.0f};
  h.receive(1, ObjectSample{0, placed(7), 0, s}, kChannelObjectSamples);
  h.run(250'000);
  REQUIRE(h.session.stats().boss_kept_after_event > 0);
  h.clear();
  h.receive(1, PlayerStatus{0, status::dead}, kChannelSession);
  h.run(500'000);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  h.receive(1, HandoverState{0, placed(7), 0, s}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.join(3, "Saria");
  h.receive(3, present_in("Field", {placed(7)}), kChannelOwnership);
  h.stand(3, 2);
  h.receive(3, boss_presence(object_presence::awake | object_presence::targeting), kChannelOwnership);
  h.clear();
  for (int i = 0; i < 24; ++i) {  // 6 s: past the 5 s cooldown, well inside the old owner's 15 s hold
    h.receive(2, ObjectSample{0, placed(7), 1, s}, kChannelObjectSamples);
    h.run(250'000);
  }
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(7), 1, 3}});
}

TEST_CASE("boss-die-0116: a boss dying or in a cutscene never stalls: its fight lock stays (no hand-over mid-death)") {
  SessionConfig config = quiet_config();
  config.boss_near_hold_us = 0;
  struct Held {
    const char* animation;
    std::int32_t life;
  };
  // Every boss's death and cut as its samples carry them: an own death move before the outro (Gohma's 'Die' at 1,
  // as the test kill left her), any move at life 0 (a Bongo Bongo hand down), a cut's and an AS file's animations.
  for (const Held held : {Held{"Die", 1}, Held{"Dead_Loop", 3}, Held{"Damage_Death", 0}, Held{"Wait", 0},
                          Held{"C01-Enemy_DungeonBoss_Gohma-A-0", 21},
                          Held{"AS-C10-Dm_FireTemple_BossIn_Enemy_DungeonBoss_Volvagia-A-0", 24}}) {
    CAPTURE(std::string(held.animation));
    OwnerHarness h(config);
    h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
    h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    for (std::uint64_t t = 0; t < 2 * config.boss_stall_us; t += kSecond) {
      h.receive(1, ObjectSample{0, placed(7), 0, held_move(held.animation, held.life)}, kChannelObjectSamples);
      h.run(kSecond);
    }
    CHECK(h.session.stats().boss_stalled == 0);
    CHECK(h.session.object_in_fight(placed(7), h.now));
  }
}

TEST_CASE("row 149: a stuck boss's freed fight lets a copy's chase hand it over") {
  SessionConfig config = quiet_config();
  config.boss_near_hold_us = 0;
  OwnerHarness h(config);
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 34);
  h.stand(2, 60);
  ObjectPresent chase = present_in("Field", {placed(7)});
  chase.objects[0].flags = object_presence::targeting;
  h.receive(2, chase, kChannelOwnership);
  // In its fight the chase moves nothing.
  for (std::uint64_t t = 0; t < config.boss_stall_us - 2 * kSecond; t += kSecond) {
    h.receive(1, ObjectSample{0, placed(7), 0, held_move("Rolling_Loop", 24)}, kChannelObjectSamples);
    h.run(kSecond);
  }
  CHECK(h.asks() == 0);
  // Stuck: the fight is freed and the chase hands it to the chasing game.
  for (int i = 0; i < 6 && h.asks() == 0; ++i) {
    h.receive(1, ObjectSample{0, placed(7), 0, held_move("Rolling_Loop", 24)}, kChannelObjectSamples);
    h.run(kSecond);
  }
  CHECK(h.session.stats().boss_stalled == 1);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
}

TEST_CASE("row 222 follow-up: a boss part cut loose from its group keeps the group's fight, so no chase moves it") {
  // Twinrova's merge: the battle manager (7) and the sisters leave every game, Twinrova (8) stays. Every fight mark
  // of the group was on its root; on her own she must still be in that fight, or a copy's chase hands her over.
  auto fight_on_root = [](OwnerHarness& h) {
    h.receive(1, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
    h.receive(2, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}, {placed(8), placed(7), object_group::boss}}},
              kChannelOwnership);
    h.stand(1, 34);
    h.stand(2, 60);
    ObjectState s = state_at(0, 24);
    s.state = object_state::in_fight;
    h.receive(1, ObjectSample{0, placed(8), 0, s}, kChannelObjectSamples);
    CHECK(h.session.object_in_fight(placed(8), h.now));  // (read through its root)
  };
  auto chase = [](OwnerHarness& h) {
    h.clear();
    ObjectPresent p = present_in("Field", {placed(8)});
    p.objects[0].flags = object_presence::targeting;
    h.receive(2, p, kChannelOwnership);
    for (int i = 0; i < 8; ++i) h.run(kSecond);
  };
  SessionConfig config = quiet_config();
  config.boss_near_hold_us = 0;
  {
    // The root forgotten (nobody has it loaded any more).
    OwnerHarness h(config);
    fight_on_root(h);
    h.receive(2, present_in("Field", {placed(8)}), kChannelOwnership);
    h.receive(1, present_in("Field", {placed(8)}), kChannelOwnership);
    CHECK_FALSE(h.session.object_owner(placed(7)).has_value());
    CHECK(h.session.object_in_fight(placed(8), h.now));
    chase(h);
    CHECK(h.asks() == 0);
    CHECK(h.session.object_owner(placed(8)) == owned(1, 0));
  }
  {
    // The part made a root of its own by a game's group list.
    OwnerHarness h(config);
    fight_on_root(h);
    h.receive(1, ObjectGroup{0, {{placed(8), placed(8), object_group::boss}}}, kChannelOwnership);
    CHECK(h.session.object_in_fight(placed(8), h.now));
    chase(h);
    CHECK(h.asks() == 0);
  }
}

TEST_CASE("row 149: a boss stuck in one move with no animation or life in its samples is never judged") {
  SessionConfig config = quiet_config();
  config.boss_near_hold_us = 0;
  OwnerHarness h(config);
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  for (std::uint64_t t = 0; t < 2 * config.boss_stall_us; t += kSecond) {
    ObjectState s = state_at(0, 24);
    s.state = object_state::in_fight;
    h.receive(1, ObjectSample{0, placed(7), 0, s}, kChannelObjectSamples);
    h.run(kSecond);
  }
  CHECK(h.session.stats().boss_stalled == 0);
  CHECK(h.session.object_in_fight(placed(7), h.now));
}

TEST_CASE("row 149: a boss part first listed by another game takes its root's owner at the link, no ask") {
  OwnerHarness h;
  // King Dodongo (7) is player 1's; his roll centre (8), made anew in every game, was listed by player 2 first.
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
  h.receive(1, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
  CHECK(h.session.object_owner(placed(8)) == owned(2, 0));
  h.clear();
  h.receive(1, ObjectGroup{0, {{placed(8), placed(7), object_group::boss}}}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(8)) == owned(1, 1));
  CHECK(h.session.stats().parts_to_root == 1);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  // Player 2's game learns it is a copy now.
  const auto told = messages_to<ObjectOwner>(h, 2);
  REQUIRE_FALSE(told.empty());
  CHECK(told.back().id == placed(8));
  CHECK(told.back().owner == 1);
}

TEST_CASE("SH5: a fresh own_owner part keeps its own player at the link (no move to its root's owner)") {
  // review-fix-boss-sync-adult1-p1 CHANGES 1, the server side of BossPartRoot: row 149's fresh-part rule would move a
  // tentacle player 2 listed first to Morpha's owner (player 1), and part_owner would pick it back: two hand-overs.
  OwnerHarness h;
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
  h.receive(1, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(8)) == owned(2, 0));
  h.clear();
  h.receive(1, ObjectGroup{0, {{placed(8), placed(7), object_group::boss | object_group::own_owner}}},
            kChannelOwnership);
  CHECK(h.session.object_owner(placed(8)) == owned(2, 0));
  CHECK(h.session.stats().parts_to_root == 0);
  // (the link's own announce may tell it again; it never says the root's owner)
  for (const ObjectOwner& told : messages_to<ObjectOwner>(h, 2)) {
    if (told.id == placed(8)) CHECK(told.owner == 2);
  }
}

TEST_CASE("row 149: an older part, or one whose root's owner does not have it, goes by the hand-over ask as before") {
  {
    OwnerHarness h;
    h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
    h.receive(2, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
    h.receive(1, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
    h.run(SessionConfig{}.part_fresh_us + kSecond);
    h.clear();
    h.receive(1, ObjectGroup{0, {{placed(8), placed(7), object_group::boss}}}, kChannelOwnership);
    CHECK(h.session.stats().parts_to_root == 0);
    h.run(250'000);
    CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(8), 0, 1}});
  }
  {
    // The root's owner has not listed the part: nothing to give it.
    OwnerHarness h;
    h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
    h.receive(2, present_in("Field", {placed(7), placed(8)}), kChannelOwnership);
    h.receive(2, ObjectGroup{0, {{placed(8), placed(7), object_group::boss}}}, kChannelOwnership);
    CHECK(h.session.stats().parts_to_root == 0);
    CHECK(h.session.object_owner(placed(8)) == owned(2, 0));
  }
}

// A young (child) Link's sample: only a child is ever lifted (owner rule, Session::on_lift).
PlayerSample young_at(const std::string& scene, Vec3 position, Age age = Age::child) {
  PlayerSample s = sample_at(scene, position);
  s.age = age;
  return s;
}

TEST_CASE("player lift: passed to the one player named, only between sharing games") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  // Nobody shares yet: the lifter's own ask is dropped.
  h.receive(1, LiftAsk{0, 2, 0}, kChannelOwnership);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().lifts_dropped == 1);
  // The lifter shares, the lifted does not: the server answers not_sharing.
  h.receive(1, LiftShare{true}, kChannelOwnership);
  h.receive(1, LiftAsk{0, 2, 6}, kChannelOwnership);
  CHECK(h.to(2).empty());
  // lift-model: the server's own answer names the asked lift.
  CHECK(only_message_to<LiftAnswer>(h, 1) == LiftAnswer{2, 1, LiftRefusal::not_sharing, 6});
  CHECK(h.session.stats().lifts_not_sharing == 1);
  // Both share: the ask goes to the lifted only, with the lifter written in.
  h.clear();
  h.receive(2, LiftShare{true}, kChannelOwnership);
  for (ConnectionId id = 1; id <= 3; ++id) {
    h.receive(id, young_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  }
  h.clear();
  h.receive(1, LiftAsk{0, 2, 9}, kChannelOwnership);
  CHECK(h.to(3).empty());
  CHECK(only_message_to<LiftAsk>(h, 2) == LiftAsk{1, 2, 9});  // lift-model: the number passes through
  // The answer to the lifter only, and the places to the lifted only.
  h.clear();
  h.receive(2, LiftAnswer{0, 1, LiftRefusal::none, 0}, kChannelOwnership);
  CHECK(only_message_to<LiftAnswer>(h, 1) == LiftAnswer{2, 1, LiftRefusal::none, 0});
  CHECK(h.to(3).empty());
  h.clear();
  h.receive(1, LiftPlace{0, 2, LiftPhase::held, {1, 2, 3}, 0, {}, {}}, kChannelPlayerSamples);
  CHECK(only_message_to<LiftPlace>(h, 2) == LiftPlace{1, 2, LiftPhase::held, {1, 2, 3}, 0, {}, {}});
  CHECK(h.to(3).empty());
  CHECK(h.session.stats().lifts_relayed == 3);
  // To a player who is not there, or to itself: dropped.
  h.clear();
  h.receive(1, LiftAsk{0, 4, 0}, kChannelOwnership);
  CHECK(h.sent.empty());
  // A game that stops sharing gets nothing more.
  h.receive(2, LiftShare{false}, kChannelOwnership);
  h.receive(1, LiftPlace{0, 2, LiftPhase::landed, {1, 2, 3}, 0, {}, {}}, kChannelPlayerSamples);
  CHECK(h.to(2).empty());
}

TEST_CASE("player lift: a third sharing game in the scene gets the places and the end, never the ask") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.join(4, "Darunia");
  for (ConnectionId id = 1; id <= 4; ++id) {
    h.receive(id, LiftShare{true}, kChannelOwnership);
    h.receive(id, young_at(id == 4 ? "Kakariko" : "Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  }
  h.clear();
  h.receive(1, LiftAsk{0, 2, 5}, kChannelOwnership);
  CHECK(only_message_to<LiftAsk>(h, 2) == LiftAsk{1, 2, 5});
  CHECK(h.to(3).empty());  // an ask takes nothing on a third game
  h.clear();
  h.receive(1, LiftPlace{0, 2, LiftPhase::held, {1, 2, 3}, 5, {}, {}}, kChannelPlayerSamples);
  CHECK(only_message_to<LiftPlace>(h, 2) == LiftPlace{1, 2, LiftPhase::held, {1, 2, 3}, 5, {}, {}});
  CHECK(only_message_to<LiftPlace>(h, 3) == LiftPlace{1, 2, LiftPhase::held, {1, 2, 3}, 5, {}, {}});
  CHECK(h.to(4).empty());  // another scene
  CHECK(h.to(1).empty());  // never back to the sender
  h.clear();
  h.receive(2, LiftAnswer{0, 1, LiftRefusal::freed, 5}, kChannelOwnership);
  CHECK(only_message_to<LiftAnswer>(h, 1) == LiftAnswer{2, 1, LiftRefusal::freed, 5});
  CHECK(only_message_to<LiftAnswer>(h, 3) == LiftAnswer{2, 1, LiftRefusal::freed, 5});
  CHECK(h.to(4).empty());
  CHECK(h.session.stats().lifts_watched == 2);
  // A third game that stops sharing gets nothing more.
  h.receive(3, LiftShare{false}, kChannelOwnership);
  h.clear();
  h.receive(1, LiftPlace{0, 2, LiftPhase::landed, {1, 2, 3}, 5, {}, {}}, kChannelPlayerSamples);
  CHECK(h.to(3).empty());
}

TEST_CASE("player lift: an ask whose lifter's place is not known, or not in the lifted's scene, is refused") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, LiftShare{true}, kChannelOwnership);
  h.receive(2, LiftShare{true}, kChannelOwnership);
  h.clear();
  // No samples at all: answered too_far, nothing reaches the lifted.
  h.receive(1, LiftAsk{0, 2, 0}, kChannelOwnership);
  CHECK(h.to(2).empty());
  CHECK(only_message_to<LiftAnswer>(h, 1) == LiftAnswer{2, 1, LiftRefusal::too_far, 0});
  CHECK(h.session.stats().lifts_unplaced == 1);
  // Another scene than the lifted's.
  h.receive(1, young_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.receive(2, young_at("Kakariko", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, LiftAsk{0, 2, 0}, kChannelOwnership);
  CHECK(h.to(2).empty());
  CHECK(only_message_to<LiftAnswer>(h, 1) == LiftAnswer{2, 1, LiftRefusal::too_far, 0});
  // The same scene, but the lifter's position stale.
  h.receive(2, young_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.now += 6'000'000;
  h.receive(2, young_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, LiftAsk{0, 2, 0}, kChannelOwnership);
  CHECK(h.to(2).empty());
  // Fresh and together: passed on.
  h.receive(1, young_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, LiftAsk{0, 2, 0}, kChannelOwnership);
  CHECK(only_message_to<LiftAsk>(h, 2) == LiftAsk{1, 2, 0});
  CHECK(h.session.stats().lifts_unplaced == 3);
}

namespace {
// PvP on real bodies: a sword strike of `seq` on `victim`.
PvpStrike strike_on(std::uint8_t victim, std::uint32_t seq) {
  PvpStrike s;
  s.victim = victim;
  s.seq = seq;
  s.seen_us = 1;
  s.amount = 8;
  s.at = {1, 2, 3};
  s.copy_at = {1, 0, 3};
  s.from = {0, 0, 2};
  return s;
}

PvpResult result_for(std::uint8_t attacker, std::uint32_t seq) {
  PvpResult r;
  r.attacker = attacker;
  r.seq = seq;
  r.amount = 8;
  r.life = 40;
  return r;
}

// Three players in the Graveyard with fresh places; 1 and 2 PVP_NATIVE.
void pvp_three(Harness& h, bool pvp_on) {
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  for (ConnectionId id = 1; id <= 3; ++id) {
    h.receive(id, sample_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  }
  h.receive(1, PvpNative{0, true}, kChannelOwnership);
  h.receive(2, PvpNative{0, true}, kChannelOwnership);
  if (pvp_on) h.receive(1, PvpMode{0, true}, kChannelSession);
  h.clear();
}
}  // namespace

TEST_CASE("pvp native: PVP_NATIVE is relayed to everyone with its sender") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  h.receive(2, PvpNative{0, true}, kChannelOwnership);
  CHECK(only_message_to<PvpNative>(h, 1) == PvpNative{2, true});
  CHECK(only_message_to<PvpNative>(h, 3) == PvpNative{2, true});
  CHECK(h.to(2).empty());
}

TEST_CASE("pvp native: a strike goes to its victim only, and only while PvP is on between native games") {
  Harness h;
  pvp_three(h, false);
  // PvP off (the default): dropped.
  h.receive(1, strike_on(2, 1), kChannelOwnership);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().pvp_strikes_dropped == 1);
  h.receive(1, PvpMode{0, true}, kChannelSession);
  h.clear();
  // On: to the victim only, with the attacker's number.
  h.receive(1, strike_on(2, 2), kChannelOwnership);
  PvpStrike want = strike_on(2, 2);
  want.player_number = 1;
  CHECK(only_message_to<PvpStrike>(h, 2) == want);
  CHECK(h.to(1).empty());
  CHECK(h.to(3).empty());
  CHECK(h.session.stats().pvp_strikes_relayed == 1);
  // To a game that is not native, from one that is not, to itself, to nobody.
  h.clear();
  h.receive(1, strike_on(3, 3), kChannelOwnership);
  h.receive(3, strike_on(1, 1), kChannelOwnership);
  h.receive(1, strike_on(1, 4), kChannelOwnership);
  h.receive(1, strike_on(9, 5), kChannelOwnership);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().pvp_strikes_dropped == 5);
  // A game that stops being native gets none.
  h.receive(2, PvpNative{0, false}, kChannelOwnership);
  h.clear();
  h.receive(1, strike_on(2, 6), kChannelOwnership);
  CHECK(h.to(2).empty());
}

TEST_CASE("pvp native: a strike between two scenes, or with a stale place, is dropped") {
  Harness h;
  pvp_three(h, true);
  h.receive(2, sample_at("Kakariko", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, strike_on(2, 1), kChannelOwnership);
  CHECK(h.to(2).empty());
  h.receive(2, sample_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.now += 6'000'000;
  h.receive(2, sample_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, strike_on(2, 2), kChannelOwnership);
  CHECK(h.to(2).empty());
  CHECK(h.session.stats().pvp_strikes_dropped == 2);
  h.receive(1, sample_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, strike_on(2, 3), kChannelOwnership);
  CHECK(messages_to<PvpStrike>(h, 2).size() == 1);
}

TEST_CASE("pvp native: a shot or blast must be the attacker's own made object") {
  Harness h;
  pvp_three(h, true);
  PvpStrike s = strike_on(2, 1);
  s.source = PvpSource::shot;
  s.object = ObjectId{ObjectKind::made, 3, 7};  // player 3's arrow
  h.receive(1, s, kChannelOwnership);
  CHECK(h.to(2).empty());
  CHECK(h.session.stats().pvp_strikes_dropped == 1);
  s.object.maker = 1;
  h.receive(1, s, kChannelOwnership);
  CHECK(messages_to<PvpStrike>(h, 2).size() == 1);
}

TEST_CASE("pvp native: more than 10 strikes a second from one attacker are dropped") {
  Harness h;
  pvp_three(h, true);
  for (std::uint32_t seq = 1; seq <= 14; ++seq) {
    h.receive(1, strike_on(2, seq), kChannelOwnership);
    h.now += 10'000;
  }
  CHECK(messages_to<PvpStrike>(h, 2).size() == 10);
  CHECK(h.session.stats().pvp_strikes_flood == 4);
  // A second later: room again.
  h.now += 1'000'000;
  h.receive(1, sample_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, strike_on(2, 15), kChannelOwnership);
  CHECK(messages_to<PvpStrike>(h, 2).size() == 1);
}

TEST_CASE("pvp native: a result is relayed once, from the victim of a strike in flight, to its scene") {
  Harness h;
  pvp_three(h, true);
  // No strike in flight: dropped.
  h.receive(2, result_for(1, 1), kChannelOwnership);
  CHECK(h.sent.empty());
  h.receive(1, strike_on(2, 1), kChannelOwnership);
  h.clear();
  // Not from the victim, or the wrong seq or attacker: dropped.
  h.receive(3, result_for(1, 1), kChannelOwnership);
  h.receive(2, result_for(1, 2), kChannelOwnership);
  h.receive(2, result_for(3, 1), kChannelOwnership);
  CHECK(h.sent.empty());
  CHECK(h.session.stats().pvp_results_dropped == 4);
  // The victim's answer: to everyone else in its scene.
  h.receive(2, result_for(1, 1), kChannelOwnership);
  PvpResult want = result_for(1, 1);
  want.player_number = 2;
  CHECK(only_message_to<PvpResult>(h, 1) == want);
  CHECK(only_message_to<PvpResult>(h, 3) == want);
  CHECK(h.to(2).empty());
  CHECK(h.session.stats().pvp_results_relayed == 1);
  // Once only.
  h.clear();
  h.receive(2, result_for(1, 1), kChannelOwnership);
  CHECK(h.sent.empty());
  // Too late: the strike is no longer in flight.
  h.receive(1, strike_on(2, 2), kChannelOwnership);
  h.now += 4'000'000;
  h.clear();
  h.receive(2, result_for(1, 2), kChannelOwnership);
  CHECK(h.sent.empty());
}

TEST_CASE("pvp native: an attacker who leaves takes its strikes in flight with it") {
  Harness h;
  pvp_three(h, true);
  h.receive(1, strike_on(2, 1), kChannelOwnership);
  h.session.disconnected(1, h.now);
  h.clear();
  h.receive(2, result_for(1, 1), kChannelOwnership);
  CHECK(messages_of<PvpResult>(h, 3).empty());
  CHECK(h.session.stats().pvp_results_dropped == 1);
}

TEST_CASE("player lift: every age is asked (owner 2026-12-14), only an age not read yet is refused not_young") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, LiftShare{true}, kChannelOwnership);
  h.receive(2, LiftShare{true}, kChannelOwnership);
  // Placed together, but the lifted player's samples carry no age yet: refused, nothing reaches it.
  h.receive(1, young_at("Graveyard", Vec3{1, 0, 0}, Age::adult), kChannelPlayerSamples);
  h.receive(2, sample_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, LiftAsk{0, 2, 0}, kChannelOwnership);
  CHECK(h.to(2).empty());
  CHECK(only_message_to<LiftAnswer>(h, 1) == LiftAnswer{2, 1, LiftRefusal::not_young, 0});
  CHECK(h.session.stats().lifts_not_young == 1);
  // Adult lifted by an adult: passed on.
  h.receive(2, young_at("Graveyard", Vec3{1, 0, 0}, Age::adult), kChannelPlayerSamples);
  h.clear();
  h.receive(1, LiftAsk{0, 2, 0}, kChannelOwnership);
  CHECK(only_message_to<LiftAsk>(h, 2) == LiftAsk{1, 2, 0});
  // Young lifted by an adult: passed on.
  h.receive(2, young_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, LiftAsk{0, 2, 0}, kChannelOwnership);
  CHECK(only_message_to<LiftAsk>(h, 2) == LiftAsk{1, 2, 0});
  // Adult lifted by a young Link: passed on.
  h.receive(1, young_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.receive(2, young_at("Graveyard", Vec3{1, 0, 0}, Age::adult), kChannelPlayerSamples);
  h.clear();
  h.receive(1, LiftAsk{0, 2, 0}, kChannelOwnership);
  CHECK(only_message_to<LiftAsk>(h, 2) == LiftAsk{1, 2, 0});
  // A later sample without an age keeps the last one (adult).
  h.receive(2, sample_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, LiftAsk{0, 2, 0}, kChannelOwnership);
  CHECK(only_message_to<LiftAsk>(h, 2) == LiftAsk{1, 2, 0});
  CHECK(h.session.stats().lifts_not_young == 1);
}

TEST_CASE("player lift: grown up while carried, the lifter's places still reach it and its answers still go") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, LiftShare{true}, kChannelOwnership);
  h.receive(2, LiftShare{true}, kChannelOwnership);
  h.receive(1, young_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.receive(2, young_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.receive(1, LiftAsk{0, 2, 0}, kChannelOwnership);
  h.receive(2, LiftAnswer{0, 1, LiftRefusal::none, 0}, kChannelOwnership);
  h.clear();
  h.receive(1, LiftPlace{0, 2, LiftPhase::held, {1, 2, 3}, 0, {}, {}}, kChannelPlayerSamples);
  CHECK(only_message_to<LiftPlace>(h, 2) == LiftPlace{1, 2, LiftPhase::held, {1, 2, 3}, 0, {}, {}});
  // lift-throw-0131-2: a throw's flying place reaches the lifted player with its velocity.
  h.clear();
  h.receive(1, LiftPlace{0, 2, LiftPhase::flying, {1, 2, 3}, 0, Vec3{5, 0, -1}, {}}, kChannelPlayerSamples);
  CHECK(only_message_to<LiftPlace>(h, 2) == LiftPlace{1, 2, LiftPhase::flying, {1, 2, 3}, 0, Vec3{5, 0, -1}, {}});
  // The lifted player is adult now (the Master Sword): an adult is carried too, so its places still reach it (its
  // own game ends the carry by the event).
  h.receive(2, young_at("Graveyard", Vec3{1, 0, 0}, Age::adult), kChannelPlayerSamples);
  h.clear();
  h.receive(1, LiftPlace{0, 2, LiftPhase::landed, {1, 2, 3}, 0, {}, {}}, kChannelPlayerSamples);
  CHECK(only_message_to<LiftPlace>(h, 2) == LiftPlace{1, 2, LiftPhase::landed, {1, 2, 3}, 0, {}, {}});
  CHECK(messages_to<LiftAnswer>(h, 1).empty());  // a place gets no answer from the server
  // Its own freed answer still reaches the lifter.
  h.receive(2, LiftAnswer{0, 1, LiftRefusal::freed, 0}, kChannelOwnership);
  CHECK(only_message_to<LiftAnswer>(h, 1) == LiftAnswer{2, 1, LiftRefusal::freed, 0});
}

TEST_CASE("lobby: the server console (coop_server --dedicated) lists, kicks, bans, unbans and mutes by number, never shows addresses") {
  Harness h;
  constexpr std::uint32_t kHome = 0x0A00A8C0;  // 192.168.0.10 in ENet's memory order
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1, kHome));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2, kHome));
  REQUIRE_FALSE(join_keyed(h, 3, "Saria", 3, kHome));
  h.clear();
  const std::string list = h.session.admin("/players", h.now);
  CHECK(list.rfind("3 player(s)", 0) == 0);
  CHECK(list.find("Zelda") != std::string::npos);
  CHECK(list.find("k:02") != std::string::npos);
  CHECK(list.find("(hosts the save)") != std::string::npos);
  CHECK(list.find("192.168") == std::string::npos);
  CHECK(list.find("10.0") == std::string::npos);
  // Kick and ban by number; a number nobody has; anything else gets the help line.
  CHECK(h.session.admin("/kick 2", h.now) == "kick 2: done");
  CHECK(h.session.player_count() == 2);
  CHECK(h.session.admin("/kick 9", h.now) == "kick 9: no player with that number");
  CHECK(h.session.admin("/kick", h.now).rfind("commands:", 0) == 0);
  CHECK(h.session.admin("/shutdown", h.now).rfind("commands:", 0) == 0);
  CHECK(h.session.admin("  /ban 3", h.now) == "ban 3: done");
  // design-perma-ban-0144: the console's ban is kept in the list; /bans shows number, date and name, never an id.
  REQUIRE(h.session.ban_list().bans() == 1);
  const std::string bans = h.session.admin("/bans", h.now);
  CHECK(bans.find("\n  1 ban ") != std::string::npos);
  CHECK(bans.find("Saria") != std::string::npos);
  CHECK(bans.find(id_hex(key_of(3))) == std::string::npos);
  h.collect();
  h.clear();
  CHECK(join_keyed(h, 4, "Sheik", 3) == Refused{RefuseReason::banned});
  h.clear();
  // Unban by the number /bans shows; a number with no ban, or a key id with no ban this session, is said so.
  CHECK(h.session.admin("/unban 7", h.now).rfind("unban: no ban with that number", 0) == 0);
  CHECK(h.session.admin("/unban k:03", h.now).rfind("unban: give", 0) == 0);
  CHECK(h.session.admin("/unban ffffffffffff", h.now) == "unban: no ban with that key id");
  CHECK(h.session.admin("/unban 1", h.now) == "unban: done");
  CHECK(h.session.ban_list().bans() == 0);
  CHECK_FALSE(join_keyed(h, 5, "Saria", 3));
  h.clear();
  // Mute: the session's host player too (the console is above every player); twice is "already".
  CHECK(h.session.admin("/mute 1 chat", h.now) == "mute 1 chat: done");
  CHECK(h.session.admin("/mute 1 chat", h.now) == "mute 1 chat: it was so already");
  CHECK(h.session.admin("/mute 1 loud", h.now).rfind("commands:", 0) == 0);
  h.clear();
  h.receive(1, Chat{0, "hello"}, kChannelSession);
  CHECK(all_to<Chat>(h, 5).empty());
  CHECK(h.session.admin("/unmute 1 chat", h.now) == "unmute 1 chat: done");
}

TEST_CASE("dedicated: the player who hosts the progress has no host powers, the console keeps moderation") {
  SessionConfig config = approving();
  config.dedicated = true;
  Harness h(config);
  h.join(1, "Link");
  REQUIRE(h.session.host() == std::optional<std::uint8_t>{1});   // (the first in hosts the session's progress)
  const JoinKnock k = knock(h, 2, "Zelda", 2);
  h.clear();
  // Join answers: not from a player.
  h.receive(1, JoinAllow{k.knock, true, false}, kChannelSession);
  CHECK(h.session.player_count() == 1);
  CHECK(h.session.stats().join_answers_stray == 1);
  // Kick, ban, mute: refused as from a guest; nothing is banned.
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  h.receive(1, LobbyAction{LobbyActionKind::mute_chat, 2}, kChannelSession);
  CHECK(h.session.stats().lobby_refused == 2);
  CHECK(h.session.ban_list().bans() == 0);
  // PvP, down but not out, difficulty: the server's settings stay.
  h.receive(1, PvpMode{0, true}, kChannelSession);
  CHECK_FALSE(h.session.pvp());
  CHECK(h.session.stats().pvp_mode_refused == 1);
  h.receive(1, DbnoMode{0, true, 60, 20, 8}, kChannelSession);
  CHECK(h.session.dbno() == DbnoMode{});
  CHECK(h.session.stats().dbno_mode_refused == 1);
  h.receive(1, Difficulty{0, false, DifficultyPreset::hard, {}}, kChannelSession);
  CHECK(h.session.difficulty() == Difficulty{});
  CHECK(h.session.stats().difficulty_refused == 1);
  // The console still acts.
  CHECK(h.session.admin("/mute 1 chat", h.now) == "mute 1 chat: done");
}

// Row 221: a child and an adult in the two eras of one place (Graveyard_Child, Graveyard_Adult) draw each other's
// puppet, so everything between the two players goes by place (coop/protocol/scene_place.hpp), as in one scene.
TEST_CASE("interest by place: the two eras of one place get every pose and sample, another place none (row 221)") {
  Harness h;
  h.join(1, "Adult");
  h.join(2, "Child");
  h.join(3, "Elsewhere");
  h.receive(1, sample_at("Graveyard_Adult", 0.0f), kChannelPlayerSamples);
  h.receive(2, sample_at("Graveyard_Child", 500.0f), kChannelPlayerSamples);
  h.receive(3, sample_at("KokiriForest_Child", 0.0f), kChannelPlayerSamples);
  h.clear();
  const std::uint8_t channel = channel_of(Message{a_pose()});
  for (int i = 0; i < 30; ++i) {
    h.now += 33'000;
    h.receive(1, a_pose(), channel);
  }
  CHECK(count_to<PlayerPose>(h, 2) == 30);  // before: 0, the child's copy slid on AS names
  CHECK(count_to<PlayerPose>(h, 3) == 0);
  h.clear();
  for (int i = 0; i < 60; ++i) {
    h.now += 16'000;
    h.receive(2, sample_at("Graveyard_Child", 500.0f), kChannelPlayerSamples);
  }
  CHECK(count_to<PlayerSample>(h, 1) == 60);  // before: every 6th
  CHECK(count_to<PlayerSample>(h, 3) == 10);
}

TEST_CASE("player lift by place: an adult lifts a child in the other era's scene of one place (row 221)") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, LiftShare{true}, kChannelOwnership);
  h.receive(2, LiftShare{true}, kChannelOwnership);
  h.receive(1, young_at("Graveyard_Adult", Vec3{1, 0, 0}, Age::adult), kChannelPlayerSamples);
  h.receive(2, young_at("Graveyard_Child", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, LiftAsk{0, 2, 0}, kChannelOwnership);
  CHECK(only_message_to<LiftAsk>(h, 2) == LiftAsk{1, 2, 0});
  // Another place, either era: still too far.
  h.receive(2, young_at("Kakariko_Child", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, LiftAsk{0, 2, 0}, kChannelOwnership);
  CHECK(h.to(2).empty());
  CHECK(only_message_to<LiftAnswer>(h, 1) == LiftAnswer{2, 1, LiftRefusal::too_far, 0});
}

TEST_CASE("pvp native by place: a strike and its result cross the two eras of one place, not two places (row 221)") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.receive(1, sample_at("Graveyard_Adult", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.receive(2, sample_at("Graveyard_Child", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.receive(3, sample_at("Kakariko_Child", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.receive(1, PvpNative{0, true}, kChannelOwnership);
  h.receive(2, PvpNative{0, true}, kChannelOwnership);
  h.receive(1, PvpMode{0, true}, kChannelSession);
  h.clear();
  h.receive(1, strike_on(2, 1), kChannelOwnership);
  CHECK(messages_to<PvpStrike>(h, 2).size() == 1);
  h.clear();
  h.receive(2, result_for(1, 1), kChannelOwnership);
  CHECK(messages_to<PvpResult>(h, 1).size() == 1);  // the attacker, in the adult scene
  CHECK(h.to(3).empty());                           // another place
  CHECK(h.session.stats().pvp_strikes_dropped == 0);
}

TEST_CASE("voice by place: the two eras of one place hear each other in range, another place does not (row 221)") {
  ObjectHarness h;  // voice_range_m 35 by default
  h.receive(1, sample_at("Graveyard_Adult", Vec3{0, 0, 0}), kChannelPlayerSamples);
  h.receive(2, sample_at("Graveyard_Child", Vec3{20, 0, 0}), kChannelPlayerSamples);
  h.receive(3, sample_at("KokiriForest_Adult", Vec3{0, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, voice_frame(1), kChannelVoice);
  CHECK(messages_to<VoiceFrame>(h, 2).size() == 1);
  CHECK(messages_to<VoiceFrame>(h, 3).empty());
  h.clear();
  h.receive(1, voice_frame(2, voice::end), kChannelVoice);
  CHECK(messages_to<VoiceFrame>(h, 2).size() == 1);
  CHECK(messages_to<VoiceFrame>(h, 3).empty());
}

// Row 212 (gerudo-212): a Gerudo Fortress cell guard that a game's own cell logic made is listed with
// object_presence::own_logic; it is owned only by such a game, whatever rule would hand it on.
namespace {
ObjectPresent logic_present(const std::string& scene, const std::vector<ObjectId>& ids, std::uint8_t flags = 0) {
  ObjectPresent p = present_in(scene, ids);
  for (auto& e : p.objects) e.flags = static_cast<std::uint8_t>(flags | object_presence::own_logic);
  return p;
}
}  // namespace

TEST_CASE("row 212: the near rule never gives a cell guard to a game that only has a copy") {
  OwnerHarness h;
  h.receive(1, logic_present("Field", {placed(7)}), kChannelOwnership);  // player 1's cell logic made it
  h.stand(1, 50);
  h.stand(2, 5);
  h.clear();
  h.run(4 * kSecond);
  CHECK(h.asks() == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  CHECK(h.session.stats().kept_by_logic >= 1);
  // Player 2's game makes its own guard too (its Link walked into that cell): now it may be player 2's.
  h.receive(2, logic_present("Field", {placed(7)}), kChannelOwnership);
  h.run(4 * kSecond);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
}

TEST_CASE("row 212: a paused or dead owner keeps its own cell guard, a game whose logic made it too takes it") {
  OwnerHarness h;
  h.receive(1, logic_present("Field", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // a fight
  h.clear();
  SUBCASE("only a copy elsewhere: it stays") {
    h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
    h.run(10 * kSecond);
    CHECK(h.asks() == 0);
    CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  }
  SUBCASE("player 2's logic made it too: it goes on there") {
    h.receive(2, logic_present("Field", {placed(7)}), kChannelOwnership);
    h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
    h.run(6'500'000);
    CHECK(h.asks() == 1);
  }
}

TEST_CASE("row 212: no boss turn to a game that only has a copy of the cell guard") {
  TurnHarness h;
  h.receive(1, logic_present("Field", {placed(7)}, object_presence::takes_turns), kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 6);
  h.stand(2, 3);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
  h.clear();
  h.run(21 * kSecond);
  attack_ends(h, 1, 0, 11);
  h.run(kSecond);
  CHECK(h.asks() == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  // A stun from player 2 (the hitter rule) does not take it either.
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  h.run(kSecond);
  CHECK(h.asks() == 0);
}

TEST_CASE("row 212: owned by a copy holder, the guard is asked back, its maker unloading it gives it to nobody") {
  OwnerHarness h;  // player 1 listed it first: player 1 owns it (an older server's hand-over, say)
  h.receive(2, logic_present("Field", {placed(7)}), kChannelOwnership);  // player 2's logic made it
  h.run(250'000);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(h.session.stats().back_to_logic == 1);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  // Player 2's game unloads it (its Link left the cell): not handed to player 1's copy.
  h.receive(2, present_in("Field", {}), kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(0, 2));
}

TEST_CASE("fix-enemy-no-owner: a cell guard left with no owner goes to its logic's game when it lists it again") {
  OwnerHarness h;  // player 1 listed it first; player 2's logic made it: asked back, player 2 owns it
  h.receive(2, logic_present("Field", {placed(7)}), kChannelOwnership);
  h.run(250'000);
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 12)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  // Player 2 walks out of the cell (or dies): nobody, player 1 holds a copy only (row 212).
  h.receive(2, present_in("Field", {}), kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(0, 2));
  h.run(2 * kSecond);
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  CHECK(h.session.object_owner(placed(7)) == owned(0, 2));  // never to the copy
  CHECK(h.session.stats().ownerless_taken == 0);
  SUBCASE("player 2 comes back: its logic makes it again, it owns it, player 1's hits count") {
    h.clear();
    h.receive(2, logic_present("Field", {placed(7)}), kChannelOwnership);
    CHECK(h.session.object_owner(placed(7)) == owned(2, 3));
    CHECK(h.session.stats().ownerless_taken == 1);
    const auto told = messages_to<ObjectOwner>(h, 1);
    REQUIRE(told.size() == 1);
    CHECK(told[0].owner == 2);
    CHECK(told[0].epoch == 3);
    CHECK(messages_to<HandoverState>(h, 2).size() == 1);  // its last state
    h.clear();
    h.receive(1, Damage{0, placed(7), 3, 2, 0, {}, {}}, kChannelOwnership);
    CHECK(messages_to<Damage>(h, 2).size() == 1);
    CHECK(h.session.stats().damage_dropped == 0);
  }
  SUBCASE("player 1 walks into the cell: its own logic makes it, it owns it") {
    h.receive(1, logic_present("Field", {placed(7)}), kChannelOwnership);
    CHECK(h.session.object_owner(placed(7)) == owned(1, 3));
    h.clear();
    h.receive(2, Damage{0, placed(7), 3, 2, 0, {}, {}}, kChannelOwnership);  // player 2 back with a copy
    CHECK(messages_to<Damage>(h, 1).size() == 1);
  }
}

// Row 222 (twinrova-222-2, option C): Twinrova's battle manager (object_presence::battle_manager) chose its sisters'
// battle state from its own game's Link the whole fight; a hand-over by the near rule or a stun put a new owner's
// manager on a state it never knew (a sister held in her attack). It moves only from an unfit owner.
namespace {
ObjectPresent manager_present(const std::string& scene, const std::vector<ObjectId>& ids) {
  ObjectPresent p = present_in(scene, ids);
  for (auto& e : p.objects) e.flags = static_cast<std::uint8_t>(e.flags | object_presence::battle_manager);
  return p;
}
}  // namespace

TEST_CASE("row 222: a battle manager's group never goes by the near rule or a stun, only from an unfit owner") {
  OwnerHarness h(near_config());
  h.receive(1, manager_present("Field", {placed(7)}), kChannelOwnership);
  h.receive(2, manager_present("Field", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // a fight
  REQUIRE(h.session.object_in_fight(placed(7), h.now));
  h.stand(1, 12);  // the owner by the wall
  h.stand(2, 3);   // player 2 at the manager's place
  h.clear();
  h.run(15 * kSecond);  // (a plain boss goes to player 2 after 10 s: issue 150's case)
  CHECK(h.asks() == 0);
  CHECK(h.session.stats().boss_to_near == 0);
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);  // a stun from player 2
  h.run(250'000);
  CHECK(h.asks() == 0);
  CHECK(h.session.stats().boss_to_hitter == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  // Its owner paused past fight_owner_paused_us: it goes on, as every boss.
  h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
  h.run(3 * kSecond);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
}

TEST_CASE("row 222: a battle manager whose attack ends after its 20 s takes no turn (orders_root above the turn rule)") {
  TurnHarness h;
  h.receive(1, turns_present("Field", {placed(7)}, object_presence::battle_manager), kChannelOwnership);
  h.receive(2, turns_present("Field", {placed(7)}, object_presence::battle_manager), kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.stand(1, 6);
  h.stand(2, 10);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // the fight begins
  h.clear();
  h.run(20 * kSecond + 500'000);
  attack_ends(h, 1, 0, 11);  // (a plain boss turns to player 2 here: "boss turns: ... round")
  h.run(250'000);
  CHECK(h.asks() == 0);
  CHECK(h.session.stats().boss_turns == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
}

// Row 232 (Dead Hand): his AI rises only for a grab in his own game, so a game whose own Link his hand holds
// (object_presence::grabbed_here on his entry) takes him, unless his owner's Link is held too.
namespace {
ObjectPresent flagged_present(const std::string& scene, const std::vector<ObjectId>& ids, std::uint8_t flags) {
  ObjectPresent p = present_in(scene, ids);
  for (auto& e : p.objects) e.flags = static_cast<std::uint8_t>(e.flags | flags);
  return p;
}
}  // namespace

TEST_CASE("row 232: a boss goes to the game whose Link its summoned piece holds, not while its owner is held too") {
  for (const bool owner_held : {false, true}) {
    CAPTURE(owner_held);
    OwnerHarness h(near_config());
    h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
    h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // a fight
    REQUIRE(h.session.object_owner(placed(7)) == owned(1, 0));
    h.clear();
    h.run(kSecond);
    CHECK(h.asks() == 0);  // nobody held: he stays
    if (owner_held) {
      h.receive(1, flagged_present("Field", {placed(7)}, object_presence::grabbed_here), kChannelOwnership);
    }
    h.receive(2, flagged_present("Field", {placed(7)}, object_presence::grabbed_here), kChannelOwnership);
    h.run(250'000);
    if (owner_held) {
      CHECK(h.asks() == 0);  // his own game answers its own grab; his turns pass him on
      CHECK(h.session.stats().boss_to_grabbed == 0);
    } else {
      CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
      CHECK(h.session.stats().boss_to_grabbed == 1);
    }
  }
}

TEST_CASE("row 232: the grab hand-over waits for the owner's attack to end, and a battle manager never takes it") {
  {
    TurnHarness h;
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, true)}, kChannelObjectSamples);  // mid-attack
    h.clear();
    h.receive(2, turns_present("Field", {placed(7)}, object_presence::grabbed_here), kChannelOwnership);
    h.run(250'000);
    CHECK(h.asks() == 0);  // he is rising for player 1's Link: not taken mid-attack
    attack_ends(h, 1, 0, 11);
    h.run(250'000);
    CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
  {
    OwnerHarness h(near_config());
    h.receive(1, manager_present("Field", {placed(7)}), kChannelOwnership);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(2, flagged_present("Field", {placed(7)},
                                 object_presence::battle_manager | object_presence::grabbed_here),
              kChannelOwnership);
    h.clear();
    h.run(kSecond);
    CHECK(h.asks() == 0);
    CHECK(h.session.stats().boss_to_grabbed == 0);
  }
}

// friend-frees: one that holds its owner's Link is not handed to the player whose hit of 0 damage it got.
TEST_CASE("friend frees: a stun on an enemy that holds its owner's Link leaves it with that player") {
  OwnerHarness h;
  h.receive(1, flagged_present("Field", {placed(7)}, object_presence::grabbed_here), kChannelOwnership);
  h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
  h.stand(1, 4);
  h.stand(2, 6);
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  CHECK(messages_to<HandoverAsk>(h, 1).empty());
  CHECK(h.session.stats().stun_to_stunner == 0);
}

// Row 306: a Cucco another player's Link holds (grabbed_here on a non-boss) goes to that game at once, through the
// owner's fight lock (its own carry or area claim, 12 s) and the hand-over cooldown; a chase (targeting) alone waits.
TEST_CASE("row 306: a held non-boss goes to its holder at once, fight lock or not, not while its owner holds it") {
  for (const int mode : {0, 1, 2}) {  // 0: player 2 holds it, 1: only a chase from player 2, 2: both hold it
    CAPTURE(mode);
    OwnerHarness h(near_config());
    h.receive(1, flagged_present("Field", {placed(7)}, object_presence::targeting), kChannelOwnership);  // its carry
    h.receive(2, present_in("Field", {placed(7)}), kChannelOwnership);
    REQUIRE(h.session.object_owner(placed(7)) == owned(1, 0));
    REQUIRE(h.session.object_in_fight(placed(7), h.now));
    h.clear();
    h.run(kSecond);
    CHECK(h.asks() == 0);
    if (mode == 2) {
      h.receive(1, flagged_present("Field", {placed(7)}, object_presence::targeting | object_presence::grabbed_here),
                kChannelOwnership);
    }
    const std::uint8_t two = mode == 1 ? object_presence::targeting
                                       : static_cast<std::uint8_t>(object_presence::targeting |
                                                                   object_presence::grabbed_here);
    h.receive(2, flagged_present("Field", {placed(7)}, two), kChannelOwnership);
    h.run(250'000);
    REQUIRE(h.session.object_in_fight(placed(7), h.now));  // (the owner's fight lock still holds)
    if (mode == 0) {
      CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
      CHECK(h.session.stats().carried_to_holder == 1);
    } else {
      CHECK(h.asks() == 0);  // a chase waits out the fight; the owner's own carry keeps it
      CHECK(h.session.stats().carried_to_holder == 0);
    }
  }
}

TEST_CASE("row 222: without the battle manager bit the same boss goes to the nearer player (as before)") {
  OwnerHarness h(near_config());
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
  h.stand(1, 12);
  h.stand(2, 3);
  h.clear();
  h.run(15 * kSecond);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
}

TEST_CASE("hand-over: every boss owner change logs its reason (review-01111-b 17)") {
  const auto said = [](const std::vector<std::string>& lines, const std::string& part) {
    return std::count_if(lines.begin(), lines.end(), [&](const std::string& l) {
      return l.starts_with("hand-over: ") && l.find(part) != std::string::npos;
    });
  };
  {  // the owner dies: player 1 -> player 2, "its owner is unfit (dead N s)"
    std::vector<std::string> lines;
    SessionConfig config = turn_config();
    config.log = [&lines](const std::string& line) { lines.push_back(line); };
    OwnerHarness h(config);
    h.stand(1, 4);
    h.stand(2, 6);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
    h.clear();
    h.receive(1, PlayerStatus{0, status::dead}, kChannelSession);
    h.run(500'000);
    REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 11)}, kChannelOwnership);
    REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
    CHECK(said(lines, "player 1 -> player 2: its owner is unfit (dead ") == 1);
    CHECK(said(lines, "no reason given") == 0);
  }
  {  // paused, no answer: the reason says so
    std::vector<std::string> lines;
    SessionConfig config = turn_config();
    config.log = [&lines](const std::string& line) { lines.push_back(line); };
    OwnerHarness h(config);
    h.stand(1, 4);
    h.stand(2, 6);
    h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
    h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
    h.clear();
    h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
    h.run(3 * kSecond);
    REQUIRE(h.asks() == 1);
    h.run(10 * kSecond);
    REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
    CHECK(said(lines, "player 1 -> player 2: its owner is unfit (paused ") == 1);
    CHECK(said(lines, "(the owner did not answer)") == 1);
  }
}

TEST_CASE("hand-over: a plain pack's root changes owner without a log line (it can change often)") {
  std::vector<std::string> lines;
  SessionConfig config = turn_config();
  config.log = [&lines](const std::string& line) { lines.push_back(line); };
  OwnerHarness h(config);
  h.stand(1, 4);
  h.stand(2, 6);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), 0}, {placed(8), placed(7), 0}}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);
  h.clear();
  h.receive(1, PlayerStatus{0, status::dead}, kChannelSession);
  h.run(15 * kSecond);  // a plain enemy's owner hold is 10 s; no answer: the change comes anyway
  REQUIRE(h.session.object_owner(placed(7)).has_value());
  CHECK(h.session.object_owner(placed(7))->first == 2);
  CHECK(std::none_of(lines.begin(), lines.end(), [](const std::string& l) { return l.starts_with("hand-over: "); }));
}

TEST_CASE("world: entries counts every scene's breaks, places, hits and cuts (row 260)") {
  WorldStore world;
  CHECK(world.entries() == 0);
  WorldBreak b;
  b.scene = "spot04";
  b.hash = 1;
  CHECK(world.on_break(b));
  WorldPlace place;
  place.scene = "spot04";
  place.hash = 2;
  world.on_place(place);
  WorldHit hit;
  hit.scene = "spot04";
  hit.hash = 3;
  world.on_hit(hit);
  world.on_hit(hit);
  CHECK(world.entries() == 4);
  CHECK(world.scenes() == 1);
  world.forget("spot04");
  CHECK(world.entries() == 0);
}

namespace {
ObjectState keyed_state(float x, std::optional<KeyedValues> plugs) {
  ObjectState s = state_at(x, 12);
  s.plugs = std::move(plugs);
  return s;
}
}  // namespace

TEST_CASE("keyed values (components 25-28, protocol 18) are kept merged, relayed as sent, handed over") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.clear();

  h.receive(1, ObjectSample{0, placed(7), 0,
                            keyed_state(1, KeyedValues{true, {{7, 1, std::int32_t{1}}, {7, 2, std::int32_t{2}}}})},
            kChannelObjectSamples);
  // A delta: relayed as it came (copies apply the change), kept merged.
  const ObjectSample delta{0, placed(7), 0,
                           keyed_state(2, KeyedValues{false, {{7, 2, KeyedRemove{}}, {7, 3, 4.5f}}})};
  h.clear();
  h.receive(1, delta, kChannelObjectSamples);
  REQUIRE(h.sent.size() == 1);
  ObjectSample relayed = delta;
  relayed.player_number = 1;
  CHECK(std::get<ObjectSample>(h.sent[0].message) == relayed);
  // A sample with no keyed values keeps them.
  h.receive(1, ObjectSample{0, placed(7), 0, keyed_state(3, std::nullopt)}, kChannelObjectSamples);
  h.clear();

  h.session.disconnected(1, h.now);
  h.collect();
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  const auto handed = messages_to<HandoverState>(h, 2);
  REQUIRE(handed.size() == 1);
  CHECK(handed[0].state == keyed_state(3, KeyedValues{true, {{7, 1, std::int32_t{1}}, {7, 3, 4.5f}}}));
  CHECK(h.session.stats().keyed_dropped == 0);
}

TEST_CASE("a late player gets a placed object's merged keyed values with its spawn (protocol 18)") {
  ObjectHarness h;
  h.receive(1, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  h.receive(1, ObjectSpawn{0, placed(7), "Room", 0,
                           keyed_state(0, KeyedValues{true, {{7, 1, std::int32_t{1}}}})},
            kChannelOwnership);
  // The owner's spawn again (its own state kept): only its keyed values merge in.
  h.receive(1, ObjectSpawn{0, placed(7), "Room", 0,
                           keyed_state(5, KeyedValues{false, {{7, 2, std::uint64_t{99}}}})},
            kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(7), 0, keyed_state(1, KeyedValues{false, {{7, 1, std::int32_t{0}}}})},
            kChannelObjectSamples);
  h.clear();

  h.receive(2, present_in("Graveyard", {placed(7)}), kChannelOwnership);
  const auto spawns = messages_to<ObjectSpawn>(h, 2);
  REQUIRE(spawns.size() == 1);
  CHECK(spawns[0].state.plugs ==
        KeyedValues{true, {{7, 1, std::int32_t{0}}, {7, 2, std::uint64_t{99}}}});
  CHECK(spawns[0].state.position == Vec3{1, 0, 0});
}

// design-boss-sync-adult1 SH5: boss parts with object_group::own_owner (Morpha's tentacles) get players of their own.
namespace {
constexpr std::uint8_t kOwnPart = object_group::boss | object_group::own_owner;

// Players 1, 2 and 3 with boss 7 (player 1's) and its parts 8, 9 and 10 loaded; the parts carry `part_flags`.
struct PartHarness : OwnerHarness {
  explicit PartHarness(std::uint8_t part_flags = kOwnPart, SessionConfig config = quiet_config())
      : OwnerHarness(std::move(config)) {
    join(3, "Saria");
    for (ConnectionId id : {1, 2, 3}) {
      receive(id, present_in("Field", {placed(7), placed(8), placed(9), placed(10)}), kChannelOwnership);
    }
    receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}, {placed(8), placed(7), part_flags},
                               {placed(9), placed(7), part_flags}, {placed(10), placed(7), part_flags}}},
            kChannelOwnership);
    receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // the fight
    clear();
  }
  // The owner's game lets part `id` go (its HANDOVER_STATE answer).
  void answer(ConnectionId from, const ObjectId& id, std::uint16_t epoch) {
    receive(from, HandoverState{0, id, epoch, state_at(0, 3)}, kChannelOwnership);
  }
};
}  // namespace

TEST_CASE("SH5: own_owner parts spread over the players, keep them, and never follow the root's owner") {
  PartHarness h;
  REQUIRE(h.session.object_owner(placed(8)) == owned(1, 0));
  REQUIRE(h.session.object_owner(placed(10)) == owned(1, 0));
  h.run(250'000);
  // One pass: one part to each empty-handed player (an asked part counts for the player it goes to).
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(8), 0, 2}, {placed(9), 0, 3}});
  h.answer(1, placed(8), 0);
  h.answer(1, placed(9), 0);
  CHECK(h.session.object_owner(placed(8)) == owned(2, 1));
  CHECK(h.session.object_owner(placed(9)) == owned(3, 1));
  CHECK(h.session.object_owner(placed(10)) == owned(1, 0));
  // One each: kept. The root stays player 1's; its parts do not follow it back (the old group-follow rule would).
  h.clear();
  h.run(10 * kSecond);
  CHECK(h.asks() == 0);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  CHECK(messages_to<HandoverAsk>(h, 3).empty());
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));

  // A re-link without the bit (an older hook) clears it: the parts follow the root's owner again.
  h.receive(1, ObjectGroup{0, {{placed(8), placed(7), object_group::boss}, {placed(9), placed(7), object_group::boss}}},
            kChannelOwnership);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(8), 1, 1}});
  CHECK(messages_to<HandoverAsk>(h, 3) == std::vector<HandoverAsk>{{placed(9), 1, 1}});
}

TEST_CASE("SH5: a stun on a part hands the root only, every part keeps its player") {
  PartHarness h(kOwnPart, stun_handover(quiet_config()));
  h.run(250'000);
  h.answer(1, placed(8), 0);
  h.answer(1, placed(9), 0);
  REQUIRE(h.session.object_owner(placed(8)) == owned(2, 1));
  REQUIRE(h.session.object_owner(placed(9)) == owned(3, 1));
  h.clear();
  h.receive(2, Damage{0, placed(9), 1, 0, 0, {}, {}}, kChannelOwnership);  // player 2 stuns its copy of 3's tentacle
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});  // the root (root_id)
  CHECK(messages_to<HandoverAsk>(h, 3).empty());
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 11)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.clear();
  h.run(10 * kSecond);
  // No part follows the root to player 2 (the group-follow rule would move 9 and 10).
  CHECK(messages_to<HandoverAsk>(h, 1).empty());
  CHECK(messages_to<HandoverAsk>(h, 3).empty());
  CHECK(h.session.object_owner(placed(8)) == owned(2, 1));
  CHECK(h.session.object_owner(placed(9)) == owned(3, 1));
  CHECK(h.session.object_owner(placed(10)) == owned(1, 0));
}

TEST_CASE("SH5: without the bit (an older hook) parts follow the root's owner as before") {
  PartHarness h(object_group::boss);
  h.run(5 * kSecond);
  CHECK(h.asks() == 0);
  CHECK(h.session.object_owner(placed(8)) == owned(1, 0));
  CHECK(h.session.object_owner(placed(9)) == owned(1, 0));
}

TEST_CASE("SH5: an unfit part owner's part is picked again, and a part in its attack is held") {
  PartHarness h;
  h.run(250'000);
  h.answer(1, placed(8), 0);
  h.answer(1, placed(9), 0);
  REQUIRE(h.session.object_owner(placed(8)) == owned(2, 1));
  h.clear();
  // Player 2 paused past fight_owner_paused_us: its part goes to the fit player holding the fewest (1 and 3 hold one
  // each: the lower number).
  h.receive(2, PlayerStatus{0, status::paused}, kChannelSession);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  h.run(2 * kSecond);
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(8), 1, 1}});

  // A part whose owner's game says it attacks (a grab) stays on that player while the attack runs.
  PartHarness held;
  held.receive(1, ObjectSample{0, placed(8), 0, attack_state(3, true)}, kChannelObjectSamples);
  held.run(250'000);
  CHECK(messages_to<HandoverAsk>(held, 1) == std::vector<HandoverAsk>{{placed(9), 0, 2}, {placed(10), 0, 3}});
}

TEST_CASE("SH5 r5: at the root's finish every own part goes to the dying boss's game and is not picked again") {
  PartHarness h;
  h.run(250'000);
  h.answer(1, placed(8), 0);
  h.answer(1, placed(9), 0);
  REQUIRE(h.session.object_owner(placed(8)) == owned(2, 1));
  h.clear();
  h.receive(1, ObjectSample{0, placed(7), 0, state_at(0, 0)}, kChannelObjectSamples);  // the root at life 0
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(8), 1, 1}});
  CHECK(messages_to<HandoverAsk>(h, 3) == std::vector<HandoverAsk>{{placed(9), 1, 1}});
  h.answer(2, placed(8), 1);
  h.answer(3, placed(9), 1);
  CHECK(h.session.object_owner(placed(8)) == owned(1, 2));
  CHECK(h.session.object_owner(placed(9)) == owned(1, 2));
  h.clear();
  h.run(10 * kSecond);  // player 1 holds all three, 2 and 3 none: part_owner would spread them, the finish keeps them
  CHECK(h.asks() == 0);
}

// design-boss-part-targets phase 1 (S1): an own part goes round at its own attack end, after its root's turn_rule.
namespace {
// Players 1 and 2 (3 too when `three`) taking turns, boss 7 (player 1's, named `root_actor`) and its own parts 8
// (and 9 when `two_parts`), all in reach; boss turns on (boss_turn_us 4 s, the default).
struct RotationHarness : OwnerHarness {
  explicit RotationHarness(const char* root_actor, bool three, bool two_parts, SessionConfig config)
      : OwnerHarness(std::move(config)) {
    if (three) join(3, "Saria");
    std::vector<ObjectId> ids{placed(7), placed(8)};
    if (two_parts) ids.push_back(placed(9));
    for (ConnectionId id : {1, 2, 3}) {
      if (id == 3 && !three) continue;
      receive(id, turns_present("Field", ids), kChannelOwnership);
      // (a new object's first presenter's flags count from its next list: the hook sends one every kPresentEveryUs)
      receive(id, turns_present("Field", ids), kChannelOwnership);
      stand(id, static_cast<float>(id * 5));
    }
    receive(1, ObjectSpawn{0, placed(7), root_actor, 0, state_at(0, 11)}, kChannelOwnership);
    std::vector<ObjectGroupEntry> group{{placed(7), placed(7), object_group::boss}, {placed(8), placed(7), kOwnPart}};
    if (two_parts) group.push_back({placed(9), placed(7), kOwnPart});
    receive(1, ObjectGroup{0, group}, kChannelOwnership);
    receive(1, ObjectSample{0, placed(7), 0, state_at(0, 11)}, kChannelObjectSamples);  // the fight
    clear();
  }
  void answer(ConnectionId from, const ObjectId& id, std::uint16_t epoch) {
    receive(from, HandoverState{0, id, epoch, state_at(0, 3)}, kChannelOwnership);
  }
  // Part `id`'s attack runs and ends in its owner's game.
  void part_attack_ends(ConnectionId owner, const ObjectId& id, std::uint16_t epoch) {
    receive(owner, ObjectSample{0, id, epoch, attack_state(3, true)}, kChannelObjectSamples);
    run(250'000);
    receive(owner, ObjectSample{0, id, epoch, attack_state(3, false)}, kChannelObjectSamples);
  }
};

SessionConfig rotation_config(std::vector<std::string>* lines = nullptr) {
  SessionConfig config = quiet_config();
  config.boss_turn_us = SessionConfig{}.boss_turn_us;
  if (lines != nullptr) config.log = [lines](const std::string& line) { lines->push_back(line); };
  return config;
}
}  // namespace

TEST_CASE("bpt S1: 1 tentacle + 2 players: the tentacle changes player at each of its attack ends, after 4 s") {
  std::vector<std::string> lines;
  RotationHarness h("Enemy_DungeonBoss_Morpha", false, false, rotation_config(&lines));
  REQUIRE(h.session.object_owner(placed(8)) == owned(1, 0));
  h.run(5 * kSecond);
  CHECK(h.asks() == 0);  // no attack end: kept
  h.part_attack_ends(1, placed(8), 0);
  h.run(250'000);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(8), 0, 2}});
  CHECK(h.session.stats().boss_part_moves == 1);
  CHECK(std::count(lines.begin(), lines.end(),
                   "boss part: Enemy_DungeonBoss_Morpha part a part -> player 2 (rotation: its attack ended)") == 1);
  h.answer(1, placed(8), 0);
  REQUIRE(h.session.object_owner(placed(8)) == owned(2, 1));
  h.clear();
  // Right away an attack end in player 2's game: not yet (4 s with one owner).
  h.part_attack_ends(2, placed(8), 1);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  h.run(4 * kSecond);
  CHECK(messages_to<HandoverAsk>(h, 2).empty());  // the next edge, not the old one
  h.part_attack_ends(2, placed(8), 1);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(8), 1, 1}});
  CHECK(h.session.stats().boss_part_moves == 2);}

TEST_CASE("bpt S1: a Twinrova sister with 3 players moves only after 4 attack ends and 12 s with one player") {
  RotationHarness h("Enemy_KotakeKoumeBattleManager", true, true, rotation_config());
  // Even out: player 1 holds both sisters, the nearest free player (2) takes one.
  h.run(250'000);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(8), 0, 2}});
  h.answer(1, placed(8), 0);
  h.clear();
  // Sister 9 on player 1: three attack ends over 13 s, kept.
  for (int i = 0; i < 3; ++i) {
    h.run(4 * kSecond);
    h.part_attack_ends(1, placed(9), 0);
    h.run(250'000);
  }
  CHECK(h.asks() == 0);
  h.part_attack_ends(1, placed(9), 0);  // the fourth
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(9), 0, 3}});
}

// design-boss-part-targets 6a: a joined attack. The body's owner's game sets object_state::parts_join on the body's
// samples while its two-hand order (the clap) is out; every own part goes to the body's owner and stays until the
// bit is gone and no part is mid-attack.
namespace {
ObjectState join_state(bool join) {
  ObjectState s = state_at(0, 11);
  if (join) s.state = object_state::parts_join;
  return s;
}
}  // namespace

TEST_CASE("bpt 6a: the join bit sends both own hands to the body's owner, holds them, and lets them go after") {
  std::vector<std::string> lines;
  RotationHarness h("Enemy_DungeonBoss_BongoBongo", false, true, rotation_config(&lines));
  // Without the bit (an older game never sets it): S1 spreads the hands, one each.
  h.run(250'000);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(8), 0, 2}});
  h.answer(1, placed(8), 0);
  REQUIRE(h.session.object_owner(placed(8)) == owned(2, 1));
  h.clear();
  h.run(2 * kSecond);
  CHECK(h.asks() == 0);
  // The clap order is out in player 1's game (the body's owner): player 2's hand comes over.
  h.receive(1, ObjectSample{0, placed(7), 0, join_state(true)}, kChannelObjectSamples);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(8), 1, 1}});
  CHECK(std::count(lines.begin(), lines.end(),
                   "boss part: Enemy_DungeonBoss_BongoBongo part a part -> player 1 (joined attack)") == 1);
  h.answer(2, placed(8), 1);
  REQUIRE(h.session.object_owner(placed(8)) == owned(1, 2));
  h.clear();
  // Held while the bit is on: no even out (player 1 holds both, player 2 none), no rotation at a hand's attack end.
  h.run(5 * kSecond);
  h.part_attack_ends(1, placed(9), 0);
  h.run(250'000);
  CHECK(h.asks() == 0);
  // The clap: both hands attack; the bit goes, a hand is still mid-attack: still held.
  h.receive(1, ObjectSample{0, placed(9), 0, attack_state(3, true)}, kChannelObjectSamples);
  h.receive(1, ObjectSample{0, placed(7), 0, join_state(false)}, kChannelObjectSamples);
  h.run(250'000);
  CHECK(h.asks() == 0);
  // Its attack ends: the hold is over and S1 spreads them again.
  h.receive(1, ObjectSample{0, placed(9), 0, attack_state(3, false)}, kChannelObjectSamples);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 1).size() == 1);
}

TEST_CASE("bpt 6a: a hand mid-attack is not pulled by a join: it comes once its attack ends") {
  RotationHarness h("Enemy_DungeonBoss_BongoBongo", true, true, rotation_config());
  h.run(250'000);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(8), 0, 2}});
  h.answer(1, placed(8), 0);
  h.clear();
  // 3 players: the hand on player 2 is in an attack when the clap order comes out in player 1's game.
  h.receive(2, ObjectSample{0, placed(8), 1, attack_state(3, true)}, kChannelObjectSamples);
  h.receive(1, ObjectSample{0, placed(7), 0, join_state(true)}, kChannelObjectSamples);
  h.run(250'000);
  CHECK(h.asks() == 0);
  h.receive(2, ObjectSample{0, placed(8), 1, attack_state(3, false)}, kChannelObjectSamples);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 2) == std::vector<HandoverAsk>{{placed(8), 1, 1}});
  CHECK(messages_to<HandoverAsk>(h, 3).empty());  // player 3 holds none: nothing to pull
}

TEST_CASE("bpt 6a: with the hands still plain parts (dev's Bongo Bongo) the bit changes nothing") {
  // 6b makes the hands own_owner parts; until then they follow the body's owner, bit or no bit.
  PartHarness h(object_group::boss);
  h.run(2 * kSecond);
  const auto before = h.asks();
  h.receive(1, ObjectSample{0, placed(7), 0, join_state(true)}, kChannelObjectSamples);
  h.run(2 * kSecond);
  CHECK(h.asks() == before);
  CHECK(h.session.stats().boss_part_moves == 0);
  CHECK(h.session.object_owner(placed(8)) == owned(1, 0));
  CHECK(h.session.object_owner(placed(9)) == owned(1, 0));
}

// design-boss-part-targets phase 4 (issue #150): Koume and Kotake as the hook sends them, own_owner parts of the
// battle manager (object_presence::battle_manager: orders_root, row 222).
namespace {
// Players 1 and 2 (3 too when `three`) taking turns; the manager 7 (player 1's) and its sisters Koume 8 and
// Kotake 9, all in reach.
struct SistersHarness : RotationHarness {
  explicit SistersHarness(bool three, std::vector<std::string>* lines = nullptr)
      : RotationHarness("Enemy_KotakeKoumeBattleManager", three, true, rotation_config(lines)) {
    for (ConnectionId id : {1, 2, 3}) {
      if (id == 3 && !three) continue;
      ObjectPresent p = turns_present("Field", {placed(7), placed(8), placed(9)});
      p.objects[0].flags = static_cast<std::uint8_t>(p.objects[0].flags | object_presence::battle_manager);
      receive(id, p, kChannelOwnership);
    }
    receive(1, ObjectSpawn{0, placed(8), "Enemy_DungeonBoss_Koume", 0, state_at(0, 11)}, kChannelOwnership);
    receive(1, ObjectSpawn{0, placed(9), "Enemy_DungeonBoss_Kotake", 0, state_at(0, 11)}, kChannelOwnership);
    clear();
  }
};
}  // namespace

TEST_CASE("bpt-4: 2 players: one sister each, kept for the stage, the manager stays on its owner") {
  std::vector<std::string> lines;
  SistersHarness h(false, &lines);
  h.run(250'000);
  // Player 1 holds both, player 2 none: Koume (the first) goes to player 2.
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(8), 0, 2}});
  CHECK(std::count(lines.begin(), lines.end(),
                   "boss part: Enemy_KotakeKoumeBattleManager part Enemy_DungeonBoss_Koume -> player 2 (even out)") == 1);
  h.answer(1, placed(8), 0);
  REQUIRE(h.session.object_owner(placed(8)) == owned(2, 1));
  h.clear();
  // Each sister's attacks end in her own player's game, again and again: one each, kept (no rotation at parity).
  for (int i = 0; i < 6; ++i) {
    h.run(4 * kSecond);
    h.part_attack_ends(1, placed(9), 0);
    h.part_attack_ends(2, placed(8), 1);
    h.run(250'000);
  }
  CHECK(h.asks() == 0);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));  // the manager: never turned (row 222)
  CHECK(h.session.object_owner(placed(8)) == owned(2, 1));
  CHECK(h.session.object_owner(placed(9)) == owned(1, 0));
  // A third player joins mid-fight: nobody holds two, so no sister changes player at the join.
  h.join(3, "Saria");
  ObjectPresent p = turns_present("Field", {placed(7), placed(8), placed(9)});
  p.objects[0].flags = static_cast<std::uint8_t>(p.objects[0].flags | object_presence::battle_manager);
  h.receive(3, p, kChannelOwnership);
  h.receive(3, p, kChannelOwnership);
  h.stand(3, 15);
  h.receive(1, ObjectSample{0, placed(9), 0, attack_state(3, true)}, kChannelObjectSamples);  // Kotake mid-attack
  h.run(5 * kSecond);
  CHECK(h.asks() == 0);
}

TEST_CASE("bpt-4: 3 players: a sister goes to the free player after 4 of her attack ends, a dying one never") {
  std::vector<std::string> lines;
  {
    SistersHarness h(true, &lines);
    h.run(250'000);
    REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(8), 0, 2}});
    h.answer(1, placed(8), 0);
    h.clear();
    lines.clear();
    for (int i = 0; i < 3; ++i) {
      h.run(4 * kSecond);
      h.part_attack_ends(1, placed(9), 0);
      h.run(250'000);
    }
    CHECK(h.asks() == 0);
    h.part_attack_ends(1, placed(9), 0);  // the fourth
    h.run(250'000);
    CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(9), 0, 3}});
    CHECK(std::count(lines.begin(), lines.end(),
                     "boss part: Enemy_KotakeKoumeBattleManager part Enemy_DungeonBoss_Kotake -> player 3 "
                     "(rotation: its attack ended)") == 1);
    CHECK(messages_to<HandoverAsk>(h, 2).empty());  // Koume stays with player 2
  }
  {
    // The same, but Kotake's fourth attack end comes with her life at 0 (her death flow): she stays.
    SistersHarness h(true);
    h.run(250'000);
    h.answer(1, placed(8), 0);
    h.clear();
    for (int i = 0; i < 3; ++i) {
      h.run(4 * kSecond);
      h.part_attack_ends(1, placed(9), 0);
      h.run(250'000);
    }
    h.part_attack_ends(1, placed(9), 0);
    h.receive(1, ObjectSample{0, placed(9), 0, state_at(0, 0)}, kChannelObjectSamples);
    h.run(5 * kSecond);
    CHECK(messages_to<HandoverAsk>(h, 1).empty());
    CHECK(h.session.object_owner(placed(9)) == owned(1, 0));
  }
}

TEST_CASE("bpt-4: the manager's owner unfit: the manager and that player's sister move, the other sister stays") {
  SistersHarness h(true);
  h.run(250'000);
  REQUIRE(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(8), 0, 2}});
  h.answer(1, placed(8), 0);
  h.clear();
  h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
  h.run(3 * kSecond);
  std::vector<ObjectId> moved;
  for (const HandoverAsk& a : messages_to<HandoverAsk>(h, 1)) moved.push_back(a.id);
  CHECK(std::count(moved.begin(), moved.end(), placed(7)) == 1);  // the manager: from an unfit owner (row 222)
  CHECK(std::count(moved.begin(), moved.end(), placed(9)) == 1);  // Kotake: her owner unfit
  CHECK(messages_to<HandoverAsk>(h, 2).empty());                  // Koume stays with player 2
  CHECK(h.session.object_owner(placed(8)) == owned(2, 1));
}

TEST_CASE("bpt S1: the turn table off gives a Twinrova sister the default row (1 attack end, 4 s)") {
  SessionConfig config = rotation_config();
  config.boss_turn_table = false;
  RotationHarness h("Enemy_KotakeKoumeBattleManager", true, true, config);
  h.run(250'000);
  h.answer(1, placed(8), 0);
  h.clear();
  h.run(4 * kSecond);
  h.part_attack_ends(1, placed(9), 0);
  h.run(250'000);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(9), 0, 3}});
}

TEST_CASE("bpt S1: boss turns off (boss_turn_us 0): no rotation") {
  SessionConfig config = rotation_config();
  config.boss_turn_us = 0;
  RotationHarness h("Enemy_DungeonBoss_Morpha", false, false, config);
  h.run(5 * kSecond);
  h.part_attack_ends(1, placed(8), 0);
  h.run(250'000);
  CHECK(h.asks() == 0);
}

// design-boss-part-targets phase 2 (S2 + S3): a boss root's turn by its row; Bongo Bongo's hands turn his group.
namespace {
// Players 1 and 2 taking turns; boss 7 (player 1's, named `actor`) with plain parts 8 and 9 (a boss's hands, or
// Gohma's larvae), all in reach.
struct TableHarness : OwnerHarness {
  explicit TableHarness(const char* actor, SessionConfig config, std::vector<std::string>* lines = nullptr)
      : OwnerHarness(with_log(std::move(config), lines)) {
    const std::vector<ObjectId> ids{placed(7), placed(8), placed(9)};
    for (ConnectionId id : {1, 2}) {
      receive(id, turns_present("Field", ids), kChannelOwnership);
      receive(id, turns_present("Field", ids), kChannelOwnership);
      stand(id, static_cast<float>(id * 5));
    }
    receive(1, ObjectSpawn{0, placed(7), actor, 0, attack_state(11, false)}, kChannelOwnership);
    receive(1, ObjectGroup{0,
                           {{placed(7), placed(7), object_group::boss},
                            {placed(8), placed(7), object_group::boss},
                            {placed(9), placed(7), object_group::boss}}},
            kChannelOwnership);
    receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);  // the fight
    clear();
  }
  static SessionConfig with_log(SessionConfig config, std::vector<std::string>* lines) {
    config.boss_turn_us = SessionConfig{}.boss_turn_us;
    if (lines != nullptr) config.log = [lines](const std::string& line) { lines->push_back(line); };
    return config;
  }
  void answer(ConnectionId from, std::uint16_t epoch) {
    receive(from, HandoverState{0, placed(7), epoch, attack_state(11, false)}, kChannelOwnership);
  }
  // Part `id`'s attack runs and ends in `owner`'s game.
  void part_attack_ends(ConnectionId owner, const ObjectId& id, std::uint16_t epoch) {
    receive(owner, ObjectSample{0, id, epoch, attack_state(3, true)}, kChannelObjectSamples);
    run(250'000);
    receive(owner, ObjectSample{0, id, epoch, attack_state(3, false)}, kChannelObjectSamples);
  }
  std::vector<HandoverAsk> root_asks(ConnectionId to) {
    std::vector<HandoverAsk> out;
    for (const auto& a : messages_to<HandoverAsk>(*this, to)) {
      if (a.id == placed(7)) out.push_back(a);
    }
    return out;
  }
};

bool said(const std::vector<std::string>& lines, const std::string& text) {
  return std::count(lines.begin(), lines.end(), text) == 1;
}
}  // namespace

TEST_CASE("design-boss-target-steer-0142 P1: a steered Queen Gohma takes no turns, one owner for the fight") {
  // Her old row was {2 attack ends, 6 s}; steered (TurnRule::steered) her owner's game puts the player she goes at
  // in her own target slot (lichii/hook/coop_boss_aim.h), so no attack end hands her over.
  std::vector<std::string> lines;
  TableHarness h("Enemy_DungeonBoss_Gohma", quiet_config(), &lines);
  REQUIRE(h.session.object_owner(placed(7)) == owned(1, 0));
  for (int i = 0; i < 6; ++i) {
    h.run(4 * kSecond);
    attack_ends(h, 1, 0, 11);
    h.run(250'000);
    CHECK(h.root_asks(1).empty());
  }
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  CHECK(std::none_of(lines.begin(), lines.end(), [](const std::string& l) { return l.rfind("boss turns:", 0) == 0; }));
}

TEST_CASE("bpt S2: the turn table off gives Gohma today's rule (every attack end, 4 s)") {
  SessionConfig config = quiet_config();
  config.boss_turn_table = false;
  std::vector<std::string> lines;
  TableHarness h("Enemy_DungeonBoss_Gohma", config, &lines);
  h.run(2 * kSecond);
  attack_ends(h, 1, 0, 11);  // (a quick first attack: under 4 s, as in today's default case)
  h.run(5 * kSecond);
  attack_ends(h, 1, 0, 11);
  h.run(250'000);
  CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(said(lines, "boss turns: Enemy_DungeonBoss_Gohma of player 1: its attack ended: to player 2 (turn 1)"));
}

// fix-dodongo-roll-0144 (issue 437; design-boss-owner-model rules 1 and 4): King Dodongo ate a bomb in a copy's game
// only; its stun (DAMAGE 0) handed him to that player mid-roll or mid-move, and the new owner's body (where its copy ate
// the bomb) took the old owner's roll corner and target: his next roll aimed across the lava pit, where no wall ends
// it. His row keeps a stun by a copy with his owner (TurnRule::stun_stays): the DAMAGE goes to the owner's game, which
// replays it, and no hand-over is asked, also not again later (boss_stun_retry_us).
TEST_CASE("fix-dodongo-roll-0144: a stun by a copy keeps King Dodongo with his owner, mid-roll too, the owner gets it") {
  std::vector<std::string> lines;
  TableHarness h("Enemy_DungeonBoss_Dodongo", quiet_config(), &lines);
  REQUIRE(h.session.object_owner(placed(7)) == owned(1, 0));
  h.run(5 * kSecond);
  h.receive(1, ObjectSample{0, placed(7), 0, boss_state("Rolling_Loop")}, kChannelObjectSamples);  // his owner's roll
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);  // a bomb he ate in player 2's game only
  CHECK(h.root_asks(1).empty());
  CHECK(messages_to<Damage>(h, 1).size() == 1);  // to the owner's game, which replays it
  CHECK(h.session.stats().boss_stun_kept == 1);
  CHECK(h.session.stats().boss_to_hitter == 0);
  h.run(3 * kSecond);  // (past boss_stun_retry_us: nothing asked again)
  CHECK(h.root_asks(1).empty());
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);  // his next stun there: the same
  h.run(kSecond);
  CHECK(h.root_asks(1).empty());
  CHECK(h.session.stats().boss_stun_kept == 2);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  const auto kept = std::count_if(lines.begin(), lines.end(), [](const std::string& l) {
    return l.rfind("boss stun: Enemy_DungeonBoss_Dodongo in ", 0) == 0 &&
           l.find("player 2's stun stays with its owner player 1 (one owner for the fight)") != std::string::npos;
  });
  CHECK(kept == 1);  // once a fight
}

TEST_CASE("fix-dodongo-roll-0144: 3 players: stuns by both copies keep King Dodongo with his owner") {
  OwnerHarness h(quiet_config());
  h.join(3, "Saria");
  h.receive(3, present_in("Field", {placed(7)}), kChannelOwnership);
  const std::vector<ObjectId> ids{placed(7)};
  for (ConnectionId id : {1, 2, 3}) {
    h.receive(id, turns_present("Field", ids), kChannelOwnership);
    h.stand(id, static_cast<float>(id * 5));
  }
  h.receive(1, ObjectSpawn{0, placed(7), "Enemy_DungeonBoss_Dodongo", 0, attack_state(11, false)}, kChannelOwnership);
  h.receive(1, ObjectGroup{0, {{placed(7), placed(7), object_group::boss}}}, kChannelOwnership);
  h.run(5 * kSecond);
  REQUIRE(h.session.object_owner(placed(7)) == owned(1, 0));
  h.clear();
  h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  h.run(2 * kSecond);
  h.receive(3, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
  h.run(2 * kSecond);
  CHECK(messages_to<HandoverAsk>(h, 1).empty());
  CHECK(h.session.stats().boss_stun_kept == 2);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
}

TEST_CASE("fix-dodongo-roll-0144: the turn table off (the way back) hands King Dodongo to his stunner, Gohma as before") {
  {
    SessionConfig config = quiet_config();
    config.boss_turn_table = false;
    TableHarness h("Enemy_DungeonBoss_Dodongo", stun_handover(config));
    h.run(5 * kSecond);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    CHECK(h.session.stats().boss_stun_kept == 0);
  }
  {
    TableHarness h("Enemy_DungeonBoss_Gohma", stun_handover(quiet_config()));  // (her row has no stun_stays)
    h.run(5 * kSecond);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    CHECK(h.session.stats().boss_stun_kept == 0);
  }
}

TEST_CASE("bpt S2: the fused Twinrova (her own root) turns after 4 attack ends and 12 s, a boss not listed at 1") {
  {
    TableHarness h("Enemy_DungeonBoss_Twinrova", quiet_config());
    for (int i = 0; i < 3; ++i) {
      h.run(4 * kSecond);
      attack_ends(h, 1, 0, 11);
      h.run(250'000);
    }
    CHECK(h.root_asks(1).empty());  // 3 ends, 13 s
    attack_ends(h, 1, 0, 11);
    h.run(250'000);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
  {
    TableHarness h("Enemy_DungeonBoss_Morpha", quiet_config());  // (Volvagia is steered since steer P3)
    h.run(2 * kSecond);
    attack_ends(h, 1, 0, 11);
    h.run(5 * kSecond);
    attack_ends(h, 1, 0, 11);
    h.run(250'000);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
}

TEST_CASE("bpt S3: a hand's attack end turns Bongo Bongo's group, never while a hand attacks or was hit lately") {
  std::vector<std::string> lines;
  TableHarness h("Enemy_DungeonBoss_BongoBongo", quiet_config(), &lines);
  REQUIRE(h.session.object_owner(placed(8)) == owned(1, 0));
  REQUIRE(h.session.object_owner(placed(9)) == owned(1, 0));
  h.run(2 * kSecond);
  h.part_attack_ends(1, placed(8), 0);  // under 4 s with one owner: no turn
  h.run(250'000);
  CHECK(h.asks() == 0);
  h.run(3 * kSecond);
  // The left hand's attack ends while the right hand's still runs: no turn.
  h.receive(1, ObjectSample{0, placed(9), 0, attack_state(3, true)}, kChannelObjectSamples);
  h.part_attack_ends(1, placed(8), 0);
  h.run(250'000);
  CHECK(h.asks() == 0);
  // A hit on the left hand (player 2's arrow) just now: no turn at the right hand's end either.
  h.receive(2, Damage{0, placed(8), 0, 1, 0, {}, {}}, kChannelOwnership);
  h.receive(1, ObjectSample{0, placed(9), 0, attack_state(3, false)}, kChannelObjectSamples);
  h.run(250'000);
  CHECK(h.root_asks(1).empty());
  h.run(3 * kSecond);
  // Calm, and the right hand's next attack ends (the body itself reads no attack: his hands' phase): the group turns.
  h.part_attack_ends(1, placed(9), 0);
  h.run(250'000);
  CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  CHECK(said(lines, "boss turns: Enemy_DungeonBoss_BongoBongo of player 1: a part's attack ended: to player 2 (turn 1)"));
}

TEST_CASE("bpt S3: only Bongo Bongo's row: a Gohma larva's attack end does not turn her, nor Bongo Bongo's hand with the table off") {
  {
    TableHarness h("Enemy_DungeonBoss_Gohma", quiet_config());
    h.run(7 * kSecond);
    h.part_attack_ends(1, placed(8), 0);
    h.run(250'000);
    h.part_attack_ends(1, placed(9), 0);
    h.run(250'000);
    CHECK(h.root_asks(1).empty());
  }
  {
    SessionConfig config = quiet_config();
    config.boss_turn_table = false;
    TableHarness h("Enemy_DungeonBoss_BongoBongo", config);
    h.run(5 * kSecond);
    h.part_attack_ends(1, placed(8), 0);
    h.run(250'000);
    CHECK(h.root_asks(1).empty());
  }
}

namespace {
HorseHit horse_hit_on(std::uint8_t owner, std::uint32_t seq) {
  HorseHit m;
  m.owner = owner;
  m.seq = seq;
  m.amount = 4;
  m.at = {1, 2, 3};
  m.from = {0, 2, 2};
  return m;
}
PlayerRide ride_flags(std::uint8_t flags) {
  PlayerRide r;
  r.flags = flags;
  r.horse = flags != 0 ? "Animal_Epona_Adult" : "";
  return r;
}
}  // namespace

TEST_CASE("horse hits: to the horse's player only, while her ride is fresh, in the hitter's scene") {
  Harness h;
  pvp_three(h, false);
  // No PLAYER_RIDE from 2 yet: no horse out.
  h.receive(1, horse_hit_on(2, 1), kChannelOwnership);
  CHECK(h.to(2).empty());
  CHECK(h.session.stats().horse_hits_dropped == 1);
  h.receive(2, ride_flags(kRideFree), kChannelPlayerSamples);
  h.clear();
  h.receive(1, horse_hit_on(2, 2), kChannelOwnership);
  HorseHit want = horse_hit_on(2, 2);
  want.player_number = 1;
  CHECK(only_message_to<HorseHit>(h, 2) == want);
  CHECK(h.to(1).empty());
  CHECK(h.to(3).empty());
  CHECK(h.session.stats().horse_hits_relayed == 1);
  // Stale ride, off, another scene: dropped.
  h.now += 2'000'000;
  h.receive(1, sample_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.receive(2, sample_at("Graveyard", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, horse_hit_on(2, 3), kChannelOwnership);
  CHECK(h.to(2).empty());
  h.receive(2, ride_flags(0), kChannelPlayerSamples);
  h.clear();
  h.receive(1, horse_hit_on(2, 4), kChannelOwnership);
  CHECK(h.to(2).empty());
  h.receive(2, ride_flags(kRideFree), kChannelPlayerSamples);
  h.receive(2, sample_at("Kakariko", Vec3{1, 0, 0}), kChannelPlayerSamples);
  h.clear();
  h.receive(1, horse_hit_on(2, 5), kChannelOwnership);
  CHECK(h.to(2).empty());
  CHECK(h.session.stats().horse_hits_dropped == 4);
}

TEST_CASE("horse hits: a ridden horse only while PvP is on, at most 10 a second from one hitter") {
  Harness h;
  pvp_three(h, false);
  h.receive(2, ride_flags(kRideRiding), kChannelPlayerSamples);
  h.clear();
  h.receive(1, horse_hit_on(2, 1), kChannelOwnership);
  CHECK(h.to(2).empty());
  h.receive(1, PvpMode{0, true}, kChannelSession);
  h.receive(2, ride_flags(kRideRiding), kChannelPlayerSamples);
  h.clear();
  for (std::uint32_t i = 0; i < 12; ++i) h.receive(1, horse_hit_on(2, 2 + i), kChannelOwnership);
  CHECK(messages_to<HorseHit>(h, 2).size() == 10);
  CHECK(h.session.stats().horse_hits_flood == 2);
}

TEST_CASE("difficulty: a Villain in the boss room is not counted in the boss fight") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);  // 2 a Villain
  hv_start(h, {1, 2});
  const BossRoom in{0, "InsideTheDekuTree", 0, BossState::in_room};
  for (const ConnectionId id : {1, 2}) {
    h.receive(id, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
    h.receive(id, in, kChannelSession);
  }
  h.clear();
  h.receive(1, BossDifficulty{}, kChannelSession);
  REQUIRE(messages_to<BossDifficulty>(h, 1).size() == 1);
  CHECK(messages_to<BossDifficulty>(h, 1)[0].players == 1);
}

TEST_CASE("heroes villains: the server knows a rejoining Villain by its key or its token, not by its name") {
  Harness h;
  h.join(1, "Link", kHomePc);
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2, kOtherPc));
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);
  hv_start(h, {1, 2});
  const auto side_of = [&](std::uint8_t player) {
    HvSide side = HvSide::hero;
    const auto told = all_to<SideState>(h, 1);
    REQUIRE_FALSE(told.empty());
    for (const SideEntry& e : told.back().players) {
      if (e.player == player) side = e.side;
    }
    return side;
  };
  REQUIRE(side_of(2) == HvSide::villain);
  // Quits; another player comes in under the same name and number: a Hero.
  h.session.disconnected(2, h.now);
  REQUIRE_FALSE(join_keyed(h, 3, "Zelda", 3, kOtherPc));
  REQUIRE(h.session.player_number(3) == std::optional<std::uint8_t>{2});
  CHECK(side_of(2) == HvSide::hero);
  // The same player under a new name: the Villain.
  REQUIRE_FALSE(join_keyed(h, 4, "Sheik", 2, kOtherPc));
  CHECK(side_of(*h.session.player_number(4)) == HvSide::villain);
  // Dropped, and back with its rejoin token alone.
  const RejoinTokenBytes token = token_of(h, 4);
  h.session.disconnected(4, h.now);
  rejoin_on(h, 5, "Sheik", kOtherPc, token);
  REQUIRE(h.session.player_number(5));
  CHECK(side_of(*h.session.player_number(5)) == HvSide::villain);
}

TEST_CASE("heroes villains: only a Hero's hit on the enemy names the Villain") {
  OwnerHarness h(quiet_config());
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);
  hv_start(h, {1, 2});
  h.stand(2, 2);
  h.receive(2, PossessAsk{0, placed(7), "Enemy_Stalchild", {0, 0, 0}, 12}, kChannelSession);
  REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
  h.receive(2, ObjectSample{0, placed(7), 1, state_at(0, 12)}, kChannelObjectSamples);
  h.clear();
  h.receive(2, ObjectSample{0, placed(7), 1, state_at(0, 10)}, kChannelObjectSamples);  // fire, a fall
  CHECK(messages_to<PossessState>(h, 1).empty());
  h.receive(1, Damage{0, placed(7), 1, 2, 0, {}, {}}, kChannelOwnership);
  h.receive(2, ObjectSample{0, placed(7), 1, state_at(0, 8)}, kChannelObjectSamples);
  REQUIRE(messages_to<PossessState>(h, 1).size() == 1);
  CHECK(messages_to<PossessState>(h, 1)[0].revealed);
}

TEST_CASE("heroes villains: teammates never hurt each other, though the PvP switch is on") {
  SessionConfig config = quiet_config();
  config.pvp = true;  // the games run PvP hits (H&V turns them on anyway): the side filter still decides
  OwnerHarness h(config);
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);  // (a Start needs a Villain; back to Hero after it)
  hv_start(h, {1, 2});
  h.receive(2, SidePick{0}, kChannelSession);
  h.clear();
  // Two Heroes, friendly fire off (the default): dropped.
  h.receive(2, PvpHit{0, 1, 1, 4, {1, 2, 3}, {0, 2, 3}}, kChannelOwnership);
  CHECK(h.to(1).empty());
  CHECK(h.session.stats().hv_hits_dropped == 1);
  CHECK(h.session.stats().pvp_hits_relayed == 0);
}

TEST_CASE("heroes villains: SIDE_SET is the host's alone") {
  OwnerHarness h(quiet_config());  // player 1 is the host
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}, {"coop", "hv_sides", "host"}}}, kChannelSession);
  h.clear();
  h.receive(2, SideSet{2, 1}, kChannelSession);  // a guest's: nothing
  CHECK(messages_to<SideState>(h, 1).empty());
  h.receive(1, SideSet{2, 1}, kChannelSession);
  const auto sides = messages_to<SideState>(h, 2);
  REQUIRE(sides.size() == 1);
  CHECK(sides[0].players[1].side == HvSide::villain);
}

TEST_CASE("heroes villains: a take locks the enemy to the Villain against the near rule, hits by side, a leaver frees it") {
  SessionConfig config = quiet_config();
  config.handover_back_us = 0;  // the near rule may give it back to the player it came from at once
  OwnerHarness h(config);       // player 1 (the host) owns enemy 7 in the Field
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);
  hv_start(h, {1, 2});
  h.stand(2, 2);
  h.clear();
  // A spirit hits nobody, though PvP is off: the side rules decide.
  h.receive(2, PvpHit{0, 1, 1, 4, {1, 2, 3}, {0, 2, 3}}, kChannelOwnership);
  CHECK(h.to(1).empty());
  CHECK(h.session.stats().hv_hits_dropped == 1);

  h.receive(2, PossessAsk{0, placed(7), "Enemy_Stalchild", {0, 0, 0}, 12}, kChannelSession);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  h.stand(2, 50);
  const auto taken = messages_to<PossessState>(h, 1);
  REQUIRE(taken.size() == 1);
  CHECK(taken[0] == PossessState{2, placed(7), 1, PossessStatus::possessed, PossessReason::none, 0, 0});
  // Player 1 stands on it, player 2 far off: the near rule would hand it over; the lock keeps it.
  h.stand(1, 0);
  h.clear();
  h.run(10 * kSecond);  // past the hand-over cooldown (5 s) and the near rule's hold (3 s)
  CHECK(messages_to<HandoverAsk>(h, 2).empty());
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  CHECK(h.session.stats().kept_by_possession > 0);
  // Villain (possessing) to Hero: relayed.
  h.clear();
  h.receive(2, PvpHit{0, 1, 1, 4, {1, 2, 3}, {0, 2, 3}}, kChannelOwnership);
  CHECK(messages_to<PvpHit>(h, 1).size() == 1);
  REQUIRE(messages_to<PossessState>(h, 1).size() == 1);
  CHECK(messages_to<PossessState>(h, 1)[0].revealed);  // its first hit names it
  // A second ask for it from the host (a Hero) is refused.
  h.clear();
  h.receive(1, PossessAsk{0, placed(7), "Enemy_Stalchild", {0, 0, 0}, 12}, kChannelSession);
  REQUIRE(messages_to<PossessState>(h, 1).size() == 1);
  CHECK(messages_to<PossessState>(h, 1)[0].reason == PossessReason::not_villain);
  // The Villain leaves: released to the others, the enemy back with the Hero.
  h.clear();
  h.session.disconnected(2, h.now);
  h.collect();
  const auto released = messages_to<PossessState>(h, 1);
  REQUIRE(released.size() == 1);
  CHECK(released[0].status == PossessStatus::released);
  CHECK(h.session.object_owner(placed(7)) == owned(1, 2));
}

TEST_CASE("heroes villains: a take needs 4 m of reach, no event, no boss room") {
  OwnerHarness h;
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);
  hv_start(h, {1, 2});
  const auto refusal = [&] {
    h.clear();
    h.receive(2, PossessAsk{0, placed(7), "Enemy_Stalchild", {0, 0, 0}, 12}, kChannelSession);
    const auto got = messages_to<PossessState>(h, 2);
    REQUIRE(got.size() == 1);
    return got[0].reason;
  };
  CHECK(refusal() == PossessReason::range);  // no place of the Villain yet
  h.stand(2, 5);
  CHECK(refusal() == PossessReason::range);
  h.stand(2, 2);
  h.receive(2, BossRoom{0, "Field", 1, BossState::in_room}, kChannelSession);
  CHECK(refusal() == PossessReason::event_or_boss_room);
  h.receive(2, BossRoom{0, "Field", 1, BossState::left}, kChannelSession);
  // Another player in the boss room: the Villain, elsewhere in the dungeon, takes as ever.
  h.receive(1, BossRoom{0, "Field", 1, BossState::in_room}, kChannelSession);
  CHECK(refusal() == PossessReason::none);
}

TEST_CASE("heroes villains: RAISE_ASK is answered to the asker, by the place asked for, and paid only when allowed") {
  OwnerHarness h;
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);
  hv_start(h, {1, 2});
  h.clear();
  h.run(250'000);
  REQUIRE(messages_to<MaliceState>(h, 2).size() == 1);
  CHECK(messages_to<MaliceState>(h, 2)[0].points == 100);
  CHECK(messages_to<MaliceState>(h, 1).empty());
  std::uint8_t number = 0;
  const auto ask = [&](ConnectionId who, float x) {
    h.stand(1, 0);
    h.stand(2, 20);
    h.clear();
    h.receive(who, RaiseAsk{0, ++number, "Enemy_Moblin", {x, 0, 0}}, kChannelSession);
    CHECK(messages_to<MaliceState>(h, who == 1 ? 2 : 1).empty());
    const auto got = messages_to<MaliceState>(h, who);
    REQUIRE(got.size() == 1);
    CHECK(got[0].ask == number);
    h.run(1'250'000);
    return got[0].reason;
  };
  CHECK(ask(1, 1) == PossessReason::not_villain);
  CHECK(ask(2, 29) == PossessReason::range);
  h.receive(2, BossRoom{0, "Field", 1, BossState::in_room}, kChannelSession);
  CHECK(ask(2, 18) == PossessReason::event_or_boss_room);
  h.receive(2, BossRoom{0, "Field", 1, BossState::left}, kChannelSession);
  h.stand(2, 7);
  h.clear();
  h.receive(2, RaiseAsk{0, 50, "Enemy_Moblin", {5, 0, 0}}, kChannelSession);  // 5 m from the Hero at 0
  REQUIRE(messages_to<MaliceState>(h, 2).size() == 1);
  CHECK(messages_to<MaliceState>(h, 2)[0].reason == PossessReason::near_hero);
  h.receive(2, RaiseAsk{0, 51, "Enemy_Moblin", {5, 0, 0}}, kChannelSession);  // at once again: no answer
  CHECK(messages_to<MaliceState>(h, 2).size() == 1);
  CHECK(h.session.stats().hv_raise_dropped == 1);
  h.run(1'250'000);
  CHECK(h.session.stats().hv_raises == 0);
  CHECK(ask(2, 18) == PossessReason::none);
  CHECK(h.session.stats().hv_raises == 1);
  CHECK(ask(2, 18) == PossessReason::no_malice);
  CHECK(h.session.stats().hv_raise_refused == 5);
}

TEST_CASE("heroes villains: no take of an enemy that is fighting or has noticed a Hero") {
  OwnerHarness h;  // player 1 (a Hero) owns enemy 7
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}, {"coop", "hv_near_m", "0"}}}, kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);
  hv_start(h, {1, 2});
  h.stand(2, 2);
  const auto refusal = [&] {
    h.clear();
    h.receive(2, PossessAsk{0, placed(7), "Enemy_Stalchild", {0, 0, 0}, 12}, kChannelSession);
    const auto got = messages_to<PossessState>(h, 2);
    REQUIRE(got.size() == 1);
    return got[0].reason;
  };
  ObjectPresent p = present_in("Field", {placed(7)});
  p.objects[0].flags = object_presence::targeting;  // its owner, a Hero: it has noticed them
  h.receive(1, p, kChannelOwnership);
  CHECK(refusal() == PossessReason::engaged);
  h.receive(1, present_in("Field", {placed(7)}), kChannelOwnership);
  h.run(13 * kSecond);  // past the fight lock
  h.stand(2, 2);
  CHECK(refusal() == PossessReason::none);
}

TEST_CASE("heroes villains: Ambush protection off, a shorter lock, chasing only, no weak-Hero rule") {
  OwnerHarness h;  // player 1 (a Hero) owns enemy 7
  const auto settings = [&](std::vector<ModSetting> more) {
    std::vector<ModSetting> all = {{"coop", "heroes_villains", "on"}, {"coop", "hv_near_m", "0"}};
    all.insert(all.end(), more.begin(), more.end());
    h.receive(1, ModSettings{0, all}, kChannelSession);
  };
  const auto refusal = [&] {
    h.clear();
    h.receive(2, PossessAsk{0, placed(7), "Enemy_Stalchild", {0, 0, 0}, 12}, kChannelSession);
    const auto got = messages_to<PossessState>(h, 2);
    REQUIRE(got.size() == 1);
    return got[0].reason;
  };
  const auto present = [&](std::uint8_t flags) {
    ObjectPresent p = present_in("Field", {placed(7)});
    p.objects[0].flags = flags;
    h.receive(1, p, kChannelOwnership);
  };
  settings({{"coop", "hv_lock_s", "3"}});
  h.receive(2, SidePick{1}, kChannelSession);
  hv_start(h, {1, 2});
  h.stand(2, 2);
  present(object_presence::in_fight);
  CHECK(refusal() == PossessReason::engaged);  // fighting, noticed any player (the default)
  settings({{"coop", "hv_engaged", "chasing"}});
  CHECK(refusal() == PossessReason::none);  // a fight that chases no Hero
  // A fresh game for the chase (that take stands in the first one).
  h = OwnerHarness{};
  settings({{"coop", "hv_engaged", "chasing"}, {"coop", "hv_lock_s", "3"}});
  h.receive(2, SidePick{1}, kChannelSession);
  hv_start(h, {1, 2});
  h.stand(2, 2);
  present(object_presence::targeting);  // its owner, a Hero: it chases them
  CHECK(refusal() == PossessReason::engaged);
  present(0);
  CHECK(refusal() == PossessReason::engaged);  // still within the host's 3 s
  h.run(4 * kSecond);
  h.stand(2, 2);
  CHECK(refusal() == PossessReason::none);

  OwnerHarness off;
  off.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}, {"coop", "hv_near_m", "0"},
                                 {"coop", "hv_ambush", "off"}, {"coop", "hv_protect", "off"}}},
              kChannelSession);
  off.receive(2, SidePick{1}, kChannelSession);
  hv_start(off, {1, 2});
  off.stand(1, 2);
  off.stand(2, 2);
  off.receive(1, PlayerStatus{0, status::paused}, kChannelSession);  // a weak Hero beside it
  ObjectPresent p = present_in("Field", {placed(7)});
  p.objects[0].flags = object_presence::targeting;
  off.receive(1, p, kChannelOwnership);
  off.clear();
  off.receive(2, PossessAsk{0, placed(7), "Enemy_Stalchild", {0, 0, 0}, 12}, kChannelSession);
  const auto got = messages_to<PossessState>(off, 2);
  REQUIRE(got.size() == 1);
  CHECK(got[0].reason == PossessReason::none);
}

// design-player-left-hold-0153 phase 3.
TEST_CASE("seat hold, heroes villains: the only Villain drops in a round: back in time still one, else the round ends") {
  for (const bool returns : {true, false}) {
    CAPTURE(returns);
    OwnerHarness h(quiet_config());
    h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}, {"coop", "hv_rounds", "on"}}}, kChannelSession);
    h.receive(2, SidePick{1}, kChannelSession);
    hv_start(h, {1, 2});
    h.stand(2, 2);
    h.receive(1, RoundState{RoundPhase::running, RoundWinner::none, RoundGoal::survive, 0, {}}, kChannelSession);
    REQUIRE(messages_to<RoundState>(h, 2).back().phase == RoundPhase::running);
    h.receive(2, PossessAsk{0, placed(7), "Enemy_Stalchild", {0, 0, 0}, 12}, kChannelSession);
    REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
    h.clear();
    const RejoinTokenBytes token = h.tokens.at(2);
    h.session.disconnected(2, h.now, {}, /*drop=*/true);
    h.collect();
    // The enemy is let go at once; no side is told changed, so nobody reads a line.
    REQUIRE(messages_to<PossessState>(h, 1).size() == 1);
    CHECK(messages_to<PossessState>(h, 1)[0].status == PossessStatus::released);
    CHECK(h.session.object_owner(placed(7)) != owned(2, 1));
    CHECK(messages_to<SideState>(h, 1).empty());
    CHECK(messages_to<RoundState>(h, 1).empty());
    if (!returns) {
      for (int s = 0; s < 31; ++s) {
        h.run(kSecond);
        h.receive(1, Ping{h.now}, kChannelSession);
        const auto rounds = messages_to<RoundState>(h, 1);
        const bool ended = !rounds.empty() && rounds.back().phase == RoundPhase::ended;
        CHECK(ended == (s >= 29));
      }
      CHECK(messages_to<RoundState>(h, 1).back().winner == RoundWinner::none);
      // Back after the hold ran out, with its token alone: the Villain it was, not a Hero.
      h.clear();
      h.connect(9);
      h.receive(9, RejoinClaim{token}, kChannelSession);
      h.receive(9, hello_from("Zelda"), kChannelSession);
      const auto late = h.session.player_number(9);
      REQUIRE(late);
      const auto told = messages_to<SideState>(h, 9);
      REQUIRE(!told.empty());
      HvSide side = HvSide::hero;
      for (const SideEntry& e : told.back().players) {
        if (e.player == *late) side = e.side;
      }
      CHECK(side == HvSide::villain);
      continue;
    }
    h.run(9 * kSecond);
    h.clear();
    h.connect(9);
    h.receive(9, RejoinClaim{token}, kChannelSession);
    h.receive(9, hello_from("Zelda"), kChannelSession);
    CHECK(h.session.player_number(9) == std::optional<std::uint8_t>{2});
    const auto sides = messages_to<SideState>(h, 9);
    REQUIRE(!sides.empty());
    REQUIRE(sides.back().players.size() == 2);
    CHECK(sides.back().players[1].side == HvSide::villain);
    REQUIRE(!messages_to<RoundState>(h, 9).empty());
    CHECK(messages_to<RoundState>(h, 9).back().phase == RoundPhase::running);
  }
}

TEST_CASE("seat hold, heroes villains: a rejoin that replaces its quiet connection keeps the side too") {
  Harness h;
  h.join(1, "Link", 0x0200000A);
  h.join(2, "Zelda", 0x0100007F);
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);
  hv_start(h, {1, 2});
  h.now += 1'500'000;
  h.receive(1, Ping{h.now}, kChannelSession);
  h.clear();
  h.connect(9, 0x0100007F);
  h.receive(9, RejoinClaim{h.tokens.at(2)}, kChannelSession);
  h.receive(9, hello_from("Zelda"), kChannelSession);
  CHECK(h.session.player_number(9) == std::optional<std::uint8_t>{2});
  const auto sides = messages_to<SideState>(h, 9);
  REQUIRE(!sides.empty());
  REQUIRE(sides.back().players.size() == 2);
  CHECK(sides.back().players[1].side == HvSide::villain);
}

TEST_CASE("heroes villains: the automatic difficulty counts the Heroes only") {
  OwnerHarness h;
  const auto two = h.session.difficulty().values;
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  CHECK(h.session.difficulty().values == two);  // two Heroes
  h.receive(2, SidePick{1}, kChannelSession);
  CHECK(h.session.difficulty().values == two);  // staged: a Villain counts once started
  h.clear();
  hv_start(h, {1, 2});
  REQUIRE(h.difficulties.size() == 2);  // both are told
  CHECK(h.difficulties[0].second.values.hp_pct < two.hp_pct);
  h.clear();
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "off"}}}, kChannelSession);
  REQUIRE(h.difficulties.size() == 2);
  CHECK(h.difficulties[0].second.values == two);
}

TEST_CASE("heroes villains: off while the session is a race") {
  OwnerHarness h;
  h.receive(1, ModSettings{0, {{"coop", "race", "on"}, {"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.clear();
  h.receive(2, SidePick{1}, kChannelSession);
  const auto sides = messages_to<SideState>(h, 2);
  REQUIRE(sides.size() == 1);
  REQUIRE(sides[0].players.size() == 2);
  CHECK(sides[0].players[1].side == HvSide::hero);  // the asker, player 2
  CHECK(sides[0].players[1].reason == SideReason::mode_off);
}

TEST_CASE("heroes villains: Open world: a guest's kill of the last boss is the win at once, told once") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(3, SidePick{1}, kChannelSession);  // 3 a Villain
  hv_start(h, {1, 2, 3});
  h.receive(1, sample_in("Field"), kChannelPlayerSamples);  // the host is outside the fight
  const auto wins = [&h](ConnectionId to) {
    int n = 0;
    for (const RoundState& r : messages_to<RoundState>(h, to)) {
      n += r.phase == RoundPhase::ended && r.winner == RoundWinner::heroes ? 1 : 0;
    }
    return n;
  };
  const BossScene death{0, "FinalBattleField", 9, BossSceneKind::outro_start, {}};
  h.clear();
  h.receive(2, death, kChannelSession);  // not in that scene: no proof
  CHECK(wins(1) == 0);
  h.receive(2, sample_in("FinalBattleField"), kChannelPlayerSamples);
  h.receive(2, death, kChannelSession);
  CHECK(wins(1) == 1);
  CHECK(wins(2) == 1);
  h.receive(2, death, kChannelSession);
  RoundState word;
  word.phase = RoundPhase::ended;
  word.winner = RoundWinner::heroes;
  h.receive(1, word, kChannelSession);  // the host's own word, later
  CHECK(wins(1) == 1);
  CHECK(wins(2) == 1);
}

TEST_CASE("horse hits: in Heroes vs Villains a ridden horse goes by the sides") {
  Harness h;
  pvp_three(h, false);
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);  // 2 a Villain
  hv_start(h, {1, 2});
  h.receive(2, ride_flags(kRideRiding), kChannelPlayerSamples);
  h.receive(3, ride_flags(kRideRiding), kChannelPlayerSamples);
  h.clear();
  h.receive(1, horse_hit_on(3, 1), kChannelOwnership);  // Hero on Hero, friendly fire off
  CHECK(h.to(3).empty());
  CHECK(h.session.stats().horse_hits_dropped == 1);
}

// R4: a boss fight's values are fixed from the players in the boss room when the boss takes its first hit.
TEST_CASE("difficulty: a boss fight is fixed for the players in the room at its first hit") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.join(4, "Darunia");  // elsewhere the whole time
  const BossRoom in{0, "InsideTheDekuTree", 0, BossState::in_room};
  const auto boss = [](std::size_t players) {
    const DifficultyValues v = auto_difficulty(players);
    return BossDifficulty{static_cast<std::uint8_t>(players), v.boss_hp_pct, v.boss_damage_pct};
  };
  for (const ConnectionId id : {1, 2, 3, 4}) {
    h.receive(id, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  }
  h.clear();
  h.receive(4, BossDifficulty{}, kChannelSession);  // a mini-boss, outside the boss room
  h.receive(1, in, kChannelSession);
  h.receive(2, in, kChannelSession);
  CHECK(messages_to<BossDifficulty>(h, 1).empty());  // no hit yet
  h.receive(1, BossDifficulty{}, kChannelSession);
  CHECK(messages_to<BossDifficulty>(h, 1) == std::vector<BossDifficulty>{boss(2)});
  CHECK(messages_to<BossDifficulty>(h, 2) == std::vector<BossDifficulty>{boss(2)});
  CHECK(messages_to<BossDifficulty>(h, 4).empty());
  // A late joiner takes the fight's values and adds nothing.
  h.clear();
  h.receive(3, in, kChannelSession);
  h.receive(3, BossDifficulty{}, kChannelSession);
  CHECK(messages_to<BossDifficulty>(h, 3) == std::vector<BossDifficulty>{boss(2)});
  CHECK(messages_to<BossDifficulty>(h, 1).empty());
  // Leavers do not lower it; one who walks out is back on the session's values.
  h.clear();
  h.receive(2, BossRoom{0, "InsideTheDekuTree", 0, BossState::left}, kChannelSession);
  h.session.disconnected(3, h.now);
  h.collect();
  CHECK(messages_to<BossDifficulty>(h, 2) == std::vector<BossDifficulty>{BossDifficulty{}});
  CHECK(messages_to<BossDifficulty>(h, 1).empty());
  // Everyone out (here: a scene change): the fight is over, and the next one counts again.
  h.clear();
  h.receive(1, sample_in("KokiriForest"), kChannelPlayerSamples);
  CHECK(messages_to<BossDifficulty>(h, 1) == std::vector<BossDifficulty>{BossDifficulty{}});
  h.clear();
  h.receive(2, in, kChannelSession);
  h.receive(2, BossDifficulty{}, kChannelSession);
  CHECK(messages_to<BossDifficulty>(h, 2) == std::vector<BossDifficulty>{boss(1)});
}

// Issue 402: a load straight into the boss room (a teleport from another scene) sends BOSS_ROOM before the
// first sample of the new scene reaches the server. That scene change must not forget the room.
TEST_CASE("difficulty: a boss room said before the scene's first sample is kept") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  const BossRoom in{0, "InsideTheDekuTree", 0, BossState::in_room};
  for (const ConnectionId id : {1, 2}) {
    h.receive(id, sample_in("KokiriForest"), kChannelPlayerSamples);
  }
  h.receive(1, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  h.receive(1, in, kChannelSession);
  h.receive(2, in, kChannelSession);  // before its first sample there
  h.receive(2, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  h.clear();
  h.receive(1, BossDifficulty{}, kChannelSession);
  REQUIRE(messages_to<BossDifficulty>(h, 2).size() == 1);
  CHECK(messages_to<BossDifficulty>(h, 2)[0].players == 2);
  // A scene change elsewhere still takes the player out of the room.
  h.clear();
  h.receive(2, sample_in("KokiriForest"), kChannelPlayerSamples);
  CHECK(messages_to<BossDifficulty>(h, 2) == std::vector<BossDifficulty>{BossDifficulty{}});
}

TEST_CASE("difficulty: paused and downed players in the boss room are not counted, and keep the fight") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.join(4, "Darunia");
  const BossRoom in{0, "InsideTheDekuTree", 0, BossState::in_room};
  for (const ConnectionId id : {1, 2, 3, 4}) {
    h.receive(id, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
    h.receive(id, in, kChannelSession);
  }
  h.receive(2, PlayerStatus{0, status::paused}, kChannelSession);
  h.receive(3, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
  h.clear();
  h.receive(1, BossDifficulty{}, kChannelSession);
  REQUIRE(messages_to<BossDifficulty>(h, 2).size() == 1);  // told the values, though not counted
  CHECK(messages_to<BossDifficulty>(h, 2)[0].players == 2);
  // The two counted leave: the paused and the downed one still hold the fight.
  h.clear();
  h.receive(1, BossRoom{0, "InsideTheDekuTree", 0, BossState::left}, kChannelSession);
  h.receive(4, BossRoom{0, "InsideTheDekuTree", 0, BossState::left}, kChannelSession);
  CHECK(messages_to<BossDifficulty>(h, 2).empty());
  CHECK(messages_to<BossDifficulty>(h, 3).empty());
}

TEST_CASE("heroes villains: a boss fight counts the Heroes in the room, not a Villain") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(3, SidePick{1}, kChannelSession);
  hv_start(h, {1, 2, 3});
  const BossRoom in{0, "InsideTheDekuTree", 0, BossState::in_room};
  for (const ConnectionId id : {1, 2, 3}) {
    h.receive(id, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
    h.receive(id, in, kChannelSession);
  }
  h.clear();
  h.receive(1, BossDifficulty{}, kChannelSession);
  const DifficultyValues v = auto_difficulty(2);
  CHECK(messages_to<BossDifficulty>(h, 1) ==
        std::vector<BossDifficulty>{BossDifficulty{2, v.boss_hp_pct, v.boss_damage_pct}});
}

// WHISPER (protocol 26, design-chat-global-private-0143 phase 2): a private chat line to one player.
TEST_CASE("whisper: to the named player only, the sender written, CHAT still goes to everyone else") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  h.receive(1, Whisper{0, 2, "psst"}, kChannelSession);
  CHECK(only_message_to<Whisper>(h, 2) == Whisper{1, 2, "psst"});
  CHECK(h.to(1).empty());  // never echoed
  CHECK(h.to(3).empty());  // a third player gets nothing
  CHECK(h.session.stats().whispers_relayed == 1);
  CHECK(h.session.stats().whisper_dropped == 0);
  h.clear();
  h.receive(1, Chat{0, "hello"}, kChannelSession);
  CHECK(only_message_to<Chat>(h, 2) == Chat{1, "hello"});
  CHECK(only_message_to<Chat>(h, 3) == Chat{1, "hello"});
  CHECK(h.to(1).empty());
}

TEST_CASE("whisper: to nobody or to the sender itself is dropped and counted") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  h.receive(1, Whisper{0, 5, "anyone?"}, kChannelSession);  // nobody has number 5
  h.receive(1, Whisper{0, 1, "me"}, kChannelSession);       // itself
  CHECK(h.to(1).empty());
  CHECK(h.to(2).empty());
  CHECK(h.session.stats().whisper_dropped == 2);
  // The target left: dropped too.
  h.session.disconnected(2, h.now);
  h.collect();
  h.clear();
  h.receive(1, Whisper{0, 2, "still there?"}, kChannelSession);
  CHECK(h.to(1).empty());
  CHECK(h.session.stats().whisper_dropped == 3);
  CHECK(h.session.stats().whispers_relayed == 0);
}

TEST_CASE("whisper: a player the host muted reaches nobody, as their CHAT") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.receive(1, LobbyAction{LobbyActionKind::mute_chat, 2}, kChannelSession);
  h.clear();
  h.receive(2, Whisper{0, 3, "spam"}, kChannelSession);
  h.receive(2, Chat{0, "spam"}, kChannelSession);
  CHECK(h.to(1).empty());
  CHECK(h.to(3).empty());
  CHECK(h.session.stats().chat_muted == 2);
  CHECK(h.session.stats().whisper_dropped == 1);
}

TEST_CASE("whisper: to a split-screen seat goes to its game's connection with the target kept, to a seat of its own game dropped") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, LocalJoin{1, "Saria"}, kChannelSession);
  REQUIRE(local_joined_to(h, 1).player_number == 3);
  h.clear();
  h.receive(2, Whisper{0, 3, "hi Saria"}, kChannelSession);
  CHECK(only_message_to<Whisper>(h, 1) == Whisper{2, 3, "hi Saria"});  // the seat's parent, for the seat
  CHECK(h.to(2).empty());
  CHECK(nothing_to_local_players(h));
  CHECK(h.session.stats().whispers_relayed == 1);
  h.clear();
  h.receive(1, Whisper{0, 3, "same screen"}, kChannelSession);  // its own game's seat
  CHECK(h.to(1).empty());
  CHECK(h.to(2).empty());
  CHECK(h.session.stats().whisper_dropped == 1);
}

TEST_CASE("chat rate: both chats together, kChatLines in kChatWindowUs per player, the next is dropped") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.clear();
  for (std::size_t i = 0; i + 1 < kChatLines; ++i) h.receive(1, Chat{0, "line"}, kChannelSession);
  h.receive(1, Whisper{0, 2, "fifth"}, kChannelSession);
  CHECK(messages_of<Chat>(h, 3).size() == kChatLines - 1);
  CHECK(messages_of<Whisper>(h, 2).size() == 1);
  h.clear();
  h.receive(1, Chat{0, "sixth"}, kChannelSession);
  h.receive(1, Whisper{0, 2, "seventh"}, kChannelSession);
  CHECK(h.to(2).empty());
  CHECK(h.to(3).empty());
  CHECK(h.session.stats().chat_limited == 2);
  // Another player has a rate of its own.
  h.receive(2, Chat{0, "mine"}, kChannelSession);
  CHECK(messages_of<Chat>(h, 3).size() == 1);
  // The window passes: it goes again.
  h.now += kChatWindowUs;
  h.clear();
  h.receive(1, Chat{0, "later"}, kChannelSession);
  CHECK(only_message_to<Chat>(h, 2) == Chat{1, "later"});
}

// fix-net-stall-drop-0143 (rows 615 646 690 701): the silence rule.
TEST_CASE("a loading player is kept past the silence limit, up to the loading limit") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(2, PlayerStatus{0, status::loading}, kChannelSession);
  h.clear();
  CHECK(h.session.silence_limit_us(2) == 30'000'000);
  CHECK(h.session.silence_limit_us(1) == 10'000'000);
  CHECK(h.session.transport_timeout_ms(2, 10'000) == 30'000);  // ENet follows
  CHECK(h.session.transport_timeout_ms(1, 10'000) == 10'000);
  for (int i = 0; i < 119; ++i) {   // 29.75 s
    h.now += 250'000;
    h.receive(1, Ping{h.now}, kChannelSession);
    h.session.tick(h.now);
    h.collect();
  }
  CHECK(h.dropped.empty());
  h.now += 250'000;   // 30 s: a truly silent loader still leaves
  h.receive(1, Ping{h.now}, kChannelSession);
  h.session.tick(h.now);
  h.collect();
  CHECK(h.dropped == std::vector<ConnectionId>{2});
}

TEST_CASE("a player whose load ended has the plain silence limit again") {
  Harness h;
  h.join(1, "Link");
  h.receive(1, PlayerStatus{0, status::loading}, kChannelSession);
  h.receive(1, PlayerStatus{0, 0}, kChannelSession);
  CHECK(h.session.silence_limit_us(1) == 10'000'000);
  CHECK(h.session.transport_timeout_ms(1, 10'000) == 10'000);
}

TEST_CASE("a server round that came late: the wait is not the players' silence, a silent one still leaves") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.clear();
  // Zelda is quiet for 9 s, then the server's thread stands still 15 s (all of Link's packets wait in the socket).
  for (int i = 0; i < 36; ++i) {
    h.now += 250'000;
    h.receive(1, Ping{h.now}, kChannelSession);
    h.session.tick(h.now);
    h.collect();
  }
  CHECK(h.dropped.empty());
  h.now += 15'000'000;
  h.receive(1, Ping{h.now}, kChannelSession);   // read before the tick (EnetServer::service)
  h.session.tick(h.now, 15'000'000, 0);
  h.collect();
  CHECK(h.dropped.empty());           // 24 s of silence, 15 of them the server's own
  CHECK(h.session.player_count() == 2);
  for (int i = 0; i < 3; ++i) {       // 9.75 s of her own silence
    h.now += 250'000;
    h.receive(1, Ping{h.now}, kChannelSession);
    h.session.tick(h.now);
    h.collect();
  }
  CHECK(h.dropped.empty());
  h.now += 250'000;                   // 10 s of her own: she leaves at the limit
  h.receive(1, Ping{h.now}, kChannelSession);
  h.session.tick(h.now);
  h.collect();
  CHECK(h.dropped == std::vector<ConnectionId>{2});
}

TEST_CASE("a round under a second late forgives nothing") {
  Harness h;
  h.join(1, "Link");
  h.clear();
  h.now += 10'000'000;
  h.session.tick(h.now, 999'999, 0);
  h.collect();
  CHECK(h.dropped == std::vector<ConnectionId>{1});
}

// fix-rejoin-scene-forgotten-0143: player 2, alone in a dungeon room, broke a pot, cut grass and killed an enemy,
// then dropped. Its auto-rejoin keeps the same game in the same room (nothing loaded anew), so the room's state is
// kept for drop_keep_us and a player who walks in later still finds it.
namespace {

struct DropHarness : Harness {
  DropHarness() {
    join(1, "Link", kHomePc);
    join(2, "Zelda", kOtherPc);
    receive(1, sample_in("Market"), kChannelPlayerSamples);
    receive(2, sample_in("DekuTree"), kChannelPlayerSamples);
    receive(2, broke("DekuTree", 0x11), kChannelSession);
    receive(2, cut_at("DekuTree", 1), kChannelSession);
    receive(2, present_in("DekuTree", {placed(7), placed(8)}), kChannelOwnership);
    receive(2, ObjectRemove{0, placed(7), 0, RemoveReason::dead, {1, 2, 3}}, kChannelOwnership);
    receive(2, present_in("DekuTree", {placed(8)}), kChannelOwnership);
    clear();
  }
  // The clock runs on; player 1 (and the rejoiner, when given) keep talking.
  void pass(std::uint64_t us, std::optional<ConnectionId> also = std::nullopt) {
    for (std::uint64_t t = 0; t < us; t += 250'000) {
      now += 250'000;
      receive(1, Ping{now}, kChannelSession);
      if (also) receive(*also, Ping{now}, kChannelSession);
      session.tick(now);
      collect();
    }
  }
  // Player 1 walks into the room: what it is told about the room's past.
  void walk_in() {
    clear();
    receive(1, sample_in("DekuTree"), kChannelPlayerSamples);
    receive(1, present_in("DekuTree", {placed(7), placed(8)}), kChannelOwnership);
  }
  bool told_all() {
    const auto kills = messages_to<ObjectRemove>(*this, 1);
    return messages_to<WorldBreak>(*this, 1).size() == 1 && messages_to<GrassCut>(*this, 1).size() == 1 &&
           kills.size() == 1 && kills[0].id == placed(7) && kills[0].reason == RemoveReason::dead;
  }
  bool told_none() {
    return messages_to<WorldBreak>(*this, 1).empty() && messages_to<GrassCut>(*this, 1).empty() &&
           messages_to<ObjectRemove>(*this, 1).empty();
  }
};

}  // namespace

TEST_CASE("a room left empty by a drop keeps its breaks, grass and kills for the rejoin and later entrants") {
  DropHarness h;
  const RejoinTokenBytes token = token_of(h, 2);
  h.pass(10'250'000);  // player 2 silent: timed out
  REQUIRE(h.session.player_count() == 1);
  CHECK(h.session.stats().drop_kept == 1);
  // Back by its auto-rejoin inside the window, in the same room.
  h.pass(20'000'000);
  rejoin_on(h, 9, "Zelda", kOtherPc, token);
  REQUIRE(h.session.player_count() == 2);
  h.receive(9, sample_in("DekuTree"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 9).size() == 1);  // (its own game shows it already: a repeat it ignores)
  h.receive(9, present_in("DekuTree", {placed(8)}), kChannelOwnership);
  h.walk_in();
  CHECK(h.told_all());
  CHECK(h.scene_counts_to(1) == std::vector<SceneEnemies>{{"DekuTree", 125}});  // its enemy count too
  // The window over, nothing is forgotten while players are in the room.
  h.pass(120'000'000, 9);
  CHECK(h.session.stats().drop_kept_forgotten == 0);
  h.receive(1, sample_in("Market"), kChannelPlayerSamples);
  h.receive(9, sample_in("Market"), kChannelPlayerSamples);  // both walk out: the games load it anew
  h.walk_in();
  CHECK(h.told_none());
}

TEST_CASE("a rejoin that replaces its quiet connection keeps the room too, and a later entrant is told") {
  DropHarness h;
  h.pass(1'500'000);  // quiet long enough for a takeover, not yet timed out
  rejoin_on(h, 9, "Zelda", kOtherPc, token_of(h, 2));
  REQUIRE(h.session.stats().rejoined == 1);
  CHECK(h.session.stats().drop_kept == 1);
  h.receive(9, sample_in("Market"), kChannelPlayerSamples);  // the rejoiner came back elsewhere
  h.walk_in();
  CHECK(h.told_all());
}

TEST_CASE("a dropped player's room stays kept when the others in it walk out before the rejoin") {
  DropHarness h;
  h.receive(1, sample_in("DekuTree"), kChannelPlayerSamples);  // player 1 is in the room too when player 2 drops
  h.pass(10'250'000);
  REQUIRE(h.session.player_count() == 1);
  CHECK(h.session.stats().drop_kept == 1);
  h.receive(1, sample_in("Market"), kChannelPlayerSamples);  // walks out: player 2's game still shows the room
  h.walk_in();
  CHECK(h.told_all());
  h.receive(1, sample_in("Market"), kChannelPlayerSamples);
  h.pass(120'000'000);  // nobody back in the window: forgotten
  CHECK(h.session.stats().drop_kept_forgotten == 1);
  h.walk_in();
  CHECK(h.told_none());
}

TEST_CASE("a drop heard a moment ago keeps the empty room for the rejoin too") {
  DropHarness h;
  h.session.disconnected(2, h.now, {}, /*drop=*/true);
  h.collect();
  CHECK(h.session.stats().drop_kept == 1);
  h.walk_in();
  CHECK(h.told_all());
}

TEST_CASE("a plain leave still forgets the empty room at once") {
  DropHarness h;
  h.session.disconnected(2, h.now);  // its game closed the connection: a leave
  h.collect();
  CHECK(h.session.stats().drop_kept == 0);
  h.walk_in();
  CHECK(h.told_none());
}

TEST_CASE("a dropped player's room is forgotten when nobody comes back in the window") {
  DropHarness h;
  h.pass(10'250'000);
  REQUIRE(h.session.player_count() == 1);
  h.pass(119'000'000);
  CHECK(h.session.stats().drop_kept_forgotten == 0);
  h.pass(1'500'000);
  CHECK(h.session.stats().drop_kept_forgotten == 1);
  h.walk_in();
  CHECK(h.told_none());
}

TEST_CASE("drop_keep_us 0 forgets a dropped player's room at once, as a leave") {
  SessionConfig off;
  off.drop_keep_us = 0;
  Harness h(off);
  h.join(1, "Link", kHomePc);
  h.join(2, "Zelda", kOtherPc);
  h.receive(2, sample_in("DekuTree"), kChannelPlayerSamples);
  h.receive(2, broke("DekuTree", 0x11), kChannelSession);
  h.now += 6'000'000;
  h.session.disconnected(2, h.now);  // silent long enough: timed out
  h.collect();
  CHECK(h.session.stats().drop_kept == 0);
  h.clear();
  h.receive(1, sample_in("DekuTree"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 1).empty());
}

TEST_CASE("fix-join-status-missing-0143: a joiner is told each player's status at once, not on its next change") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, LocalJoin{1, "Saria"}, kChannelSession);  // player 3: split screen in player 1's game
  h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
  h.receive(1, *local_envelope(1, PlayerStatus{0, static_cast<std::uint8_t>(status::in_cutscene | status::typing)}),
            kChannelSession);
  h.receive(2, PlayerStatus{0, status::loading}, kChannelSession);
  h.receive(2, PlayerStatus{0, 0}, kChannelSession);  // back to 0: nothing to tell
  h.clear();
  h.join(4, "Darunia");
  const auto msgs = h.to(4);
  REQUIRE(!msgs.empty());
  CHECK(std::holds_alternative<Welcome>(msgs.front().message));  // after WELCOME: the numbers are known
  CHECK(messages_of<PlayerStatus>(h, 4) ==
        std::vector<PlayerStatus>{{1, status::paused},
                                  {3, static_cast<std::uint8_t>(status::in_cutscene | status::typing)}});
  for (const auto& m : msgs) {
    if (std::holds_alternative<PlayerStatus>(m.message)) CHECK(m.channel == kChannelSession);
  }
  // Nobody else is sent a status by the join.
  CHECK(messages_of<PlayerStatus>(h, 1).empty());
  CHECK(messages_of<PlayerStatus>(h, 2).empty());
  // A player that leaves and comes back (a reconnect) is told again; its own old bits are gone with it.
  h.receive(4, PlayerStatus{0, status::paused}, kChannelSession);
  h.session.disconnected(4, h.now);
  h.clear();
  h.join(4, "Darunia");
  CHECK(messages_of<PlayerStatus>(h, 4) ==
        std::vector<PlayerStatus>{{1, status::paused},
                                  {3, static_cast<std::uint8_t>(status::in_cutscene | status::typing)}});
}

// design-hv-setup-menu-0144: staged, checked by the server, started by the host's Start.
TEST_CASE("heroes villains setup: staged until a Start the preflight lets through, refused per check") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);
  // Staged: told so; the sides are kept, the mode is not in force.
  REQUIRE(messages_to<HvSetup>(h, 1).size() == 1);
  CHECK(messages_to<HvSetup>(h, 1)[0].stage == HvStage::staged);
  CHECK(h.session.stats().hv_start_refused == 0);
  REQUIRE_FALSE(messages_to<HvPreflight>(h, 1).empty());
  const auto start = [&](std::uint8_t flags = 0) {
    h.clear();
    h.receive(1, HvSetup{HvStage::started, 0, flags, {}, {}}, kChannelSession);
  };
  const auto refused_for = [&](std::uint8_t player, std::uint16_t bit) {
    const auto checks = messages_to<HvPreflight>(h, 1);
    REQUIRE(checks.size() == 1);
    CHECK(messages_to<HvSetup>(h, 2).empty());
    for (const auto& p : checks[0].players) {
      if (p.player == player) return (p.bits & bit) != 0;
    }
    return false;
  };
  start();  // nobody's pack report or mod list in yet
  CHECK(refused_for(2, kHvCheckNoReady));
  CHECK(refused_for(1, kHvCheckModsPending));
  CHECK(h.session.stats().hv_start_refused == 1);
  for (const ConnectionId id : {1, 2}) h.receive(id, ModList{0, {}}, kChannelSession);
  h.receive(1, HvReady{kHvReadySpirit | kHvReadyKinds, 0}, kChannelSession);
  h.receive(2, HvReady{kHvReadySpirit, 2}, kChannelSession);  // an older pack: enemies missing
  start();
  CHECK(refused_for(2, kHvCheckKinds));
  h.receive(2, HvReady{kHvReadyKinds, 0}, kChannelSession);  // no spirit piece
  start();
  CHECK(refused_for(2, kHvCheckNoSpirit));
  h.receive(2, HvReady{kHvReadySpirit | kHvReadyKinds, 0}, kChannelSession);
  h.receive(2, ModList{0, {ModEntry{"more", "1", ModHash{1}}}}, kChannelSession);  // one mod more than the host
  start();
  CHECK(refused_for(2, kHvCheckModsDiffer));
  h.receive(2, ModList{0, {}}, kChannelSession);
  h.receive(2, SidePick{0}, kChannelSession);  // nobody a Villain
  start();
  REQUIRE(messages_to<HvPreflight>(h, 1).size() == 1);
  CHECK((messages_to<HvPreflight>(h, 1)[0].session & kHvSessionSides) != 0);
  h.receive(2, SidePick{1}, kChannelSession);
  // A guest's Start: dropped.
  h.clear();
  h.receive(2, HvSetup{HvStage::started, 0, 0, {}, {}}, kChannelSession);
  CHECK(messages_to<HvSetup>(h, 1).empty());
  // Clean: started for everyone, the sides as staged.
  start();
  REQUIRE(messages_to<HvSetup>(h, 2).size() == 1);
  CHECK(messages_to<HvSetup>(h, 2)[0].stage == HvStage::started);
  CHECK(messages_to<HvSetup>(h, 2)[0].number == 1);
  const auto sides = messages_to<SideState>(h, 2);
  REQUIRE_FALSE(sides.empty());
  CHECK(sides.back().players[1].side == HvSide::villain);
  // A check that turns red after the start: the check to all, nothing stops.
  h.clear();
  h.receive(2, ModList{0, {ModEntry{"more", "1", ModHash{1}}}}, kChannelSession);
  h.run(2 * kSecond);
  CHECK_FALSE(messages_to<HvPreflight>(h, 1).empty());
  CHECK(messages_to<HvSetup>(h, 1).empty());
  // The host's Stop: staged again, to all.
  h.clear();
  h.receive(1, HvSetup{HvStage::staged, 0, 0, {}, {}}, kChannelSession);
  REQUIRE(messages_to<HvSetup>(h, 2).size() == 1);
  CHECK(messages_to<HvSetup>(h, 2)[0].stage == HvStage::staged);
  // Mode off: the stage off to all.
  h.clear();
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "off"}}}, kChannelSession);
  REQUIRE(messages_to<HvSetup>(h, 2).size() == 1);
  CHECK(messages_to<HvSetup>(h, 2)[0].stage == HvStage::off);
}

// NEXT323: after /hv stop a notice said "1 player" with the values of two. Each game counts the Heroes by the stage it
// knows, so DIFFICULTY comes after HV_SETUP.
TEST_CASE("heroes villains setup: a start and a stop tell the stage before the difficulty") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);
  const auto stage_first = [&] {
    for (const ConnectionId id : {1, 2}) {
      std::optional<std::size_t> stage, told;
      for (std::size_t i = 0; i < h.sent.size(); ++i) {
        if (h.sent[i].to == id && std::holds_alternative<HvSetup>(h.sent[i].message)) stage = i;
      }
      for (std::size_t i = 0; i < h.difficulties.size(); ++i) {
        if (h.difficulties[i].first == id && !told) told = h.difficulty_at[i];
      }
      REQUIRE(stage);
      REQUIRE(told);
      CHECK(*stage < *told);
    }
  };
  h.clear();
  hv_start(h, {1, 2});
  stage_first();
  h.clear();
  h.receive(1, HvSetup{HvStage::staged, 0, 0, {}, {}}, kChannelSession);
  stage_first();
  h.clear();
  hv_start(h, {1, 2});
  h.clear();
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "off"}}}, kChannelSession);
  stage_first();
}

TEST_CASE("heroes villains setup: the host leaves, the others are checked against the next host, never against none") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Saria");
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);
  for (const ConnectionId id : {1, 2, 3}) {
    h.receive(id, ModList{0, {}}, kChannelSession);
    h.receive(id, HvReady{kHvReadySpirit | kHvReadyKinds, 0}, kChannelSession);
  }
  h.run(2 * kSecond);
  h.clear();
  h.session.disconnected(1, h.now);
  h.run(2 * kSecond);
  const auto checks = messages_to<HvPreflight>(h, 2);
  REQUIRE_FALSE(checks.empty());
  for (const auto& check : checks) {
    CHECK(check.players.size() == 2);
    for (const auto& p : check.players) CHECK(p.bits == 0);
  }
}

TEST_CASE("heroes villains setup: test alone, a joiner after the start, another release, off sends nothing") {
  Harness h;
  h.join(1, "Link");
  h.clear();
  h.receive(1, HvSetup{HvStage::started, 0, 0, {}, {}}, kChannelSession);  // not staged: dropped, nothing sent
  CHECK(messages_to<HvSetup>(h, 1).empty());
  CHECK(messages_to<HvPreflight>(h, 1).empty());
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}}}, kChannelSession);
  h.receive(1, HvReady{kHvReadySpirit | kHvReadyKinds, 0}, kChannelSession);
  h.receive(1, ModList{0, {}}, kChannelSession);
  h.clear();
  h.receive(1, HvSetup{HvStage::started, 0, 0, {}, {}}, kChannelSession);  // alone
  REQUIRE(messages_to<HvPreflight>(h, 1).size() == 1);
  CHECK((messages_to<HvPreflight>(h, 1)[0].session & kHvSessionAlone) != 0);
  h.clear();
  h.receive(1, HvSetup{HvStage::started, 0, kHvSetupTestAlone, {}, {}}, kChannelSession);
  REQUIRE(messages_to<HvSetup>(h, 1).size() == 1);
  CHECK(messages_to<HvSetup>(h, 1)[0].flags == kHvSetupTestAlone);
  // A joiner after the start: the stage, its side (a Hero) and the check.
  h.clear();
  Hello other = hello_from("Zelda");
  other.build_id = "coop hookshot v0.14.3";
  h.connect(2, std::nullopt);
  h.receive(2, other, kChannelSession);
  REQUIRE(messages_to<HvSetup>(h, 2).size() == 1);
  CHECK(messages_to<HvSetup>(h, 2)[0].stage == HvStage::started);
  CHECK_FALSE(messages_to<SideState>(h, 2).empty());
  const auto checks = messages_to<HvPreflight>(h, 2);
  REQUIRE(checks.size() == 1);
  REQUIRE(checks[0].players.size() == 2);
  CHECK((checks[0].players[1].bits & kHvCheckRelease) != 0);  // another co-op release
  CHECK((checks[0].players[1].bits & kHvCheckNoReady) != 0);
}

TEST_CASE("heroes villains setup: Phase 2's place goes out in HV_SETUP at the Start and to a joiner, an unknown one waits") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Zelda");
  for (const ConnectionId id : {1, 2}) {
    h.receive(id, ModList{0, {}}, kChannelSession);
    h.receive(id, HvReady{kHvReadySpirit | kHvReadyKinds, 0}, kChannelSession);
  }
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}, {"coop", "hv_place", "Market_Child"}}},
            kChannelSession);
  h.receive(2, SidePick{1}, kChannelSession);
  h.clear();
  h.receive(1, HvSetup{HvStage::started, 0, 0, {}, {}}, kChannelSession);  // a place this server does not know
  REQUIRE(messages_to<HvPreflight>(h, 1).size() == 1);
  CHECK((messages_to<HvPreflight>(h, 1)[0].session & kHvSessionPlace) != 0);
  CHECK(messages_to<HvSetup>(h, 2).empty());
  h.receive(1, ModSettings{0, {{"coop", "heroes_villains", "on"}, {"coop", "hv_place", "ForestTemple"}}},
            kChannelSession);
  h.run(2 * kSecond);
  h.clear();
  h.receive(1, HvSetup{HvStage::started, 0, 0, {}, {}}, kChannelSession);
  REQUIRE(messages_to<HvSetup>(h, 2).size() == 1);
  CHECK(messages_to<HvSetup>(h, 2)[0].scene == "ForestTemple");
  CHECK(messages_to<HvSetup>(h, 2)[0].start == "ForestTemple");
  // A joiner after the start gets the place with the stage.
  h.clear();
  h.join(3, "Saria");
  REQUIRE(messages_to<HvSetup>(h, 3).size() == 1);
  CHECK(messages_to<HvSetup>(h, 3)[0].scene == "ForestTemple");
  // Stopped: no place.
  h.clear();
  h.receive(1, HvSetup{HvStage::staged, 0, 0, {}, {}}, kChannelSession);
  REQUIRE(messages_to<HvSetup>(h, 2).size() == 1);
  CHECK(messages_to<HvSetup>(h, 2)[0].scene.empty());
}

TEST_CASE("a Link's sounds and effects and its Navi go to the others in its place only (build-sync-net-lanes-0144 P1)") {
  ObjectHarness h;
  h.receive(1, sample_in("Graveyard_Adult"), kChannelPlayerSamples);
  h.receive(2, sample_in("Graveyard_Child"), kChannelPlayerSamples);  // the same place, seven years before
  h.receive(3, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  h.clear();
  h.receive(1, LinkSound{0, "Link_Swing"}, kChannelSession);
  h.receive(1, NaviSample{0, kNaviShown, {0.5f, 1.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}}, kChannelPlayerSamples);
  REQUIRE(messages_to<LinkSound>(h, 2).size() == 1);
  CHECK(messages_to<LinkSound>(h, 2).front().player_number == 1);
  CHECK(messages_to<NaviSample>(h, 2).size() == 1);
  CHECK(messages_to<LinkSound>(h, 3).empty());
  CHECK(messages_to<NaviSample>(h, 3).empty());
  CHECK(h.session.stats().interest_skipped >= 2);
  // P3: her Navi's voice (LINK_SOUND piece kLinkEffectNavi) keeps its piece and goes the same way.
  h.clear();
  h.receive(1, LinkSound{0, "Voice_LockOnEnemy_Hey", kLinkEffectNavi}, kChannelSession);
  REQUIRE(messages_to<LinkSound>(h, 2).size() == 1);
  CHECK(messages_to<LinkSound>(h, 2).front().piece == kLinkEffectNavi);
  CHECK(messages_to<LinkSound>(h, 3).empty());
  // P3: an owner's enemy sound (ENEMY_SOUND) goes to its place only, with its sender's number.
  h.clear();
  h.receive(1, EnemySound{0, ObjectId{ObjectKind::placed, 0, 77}, "Enemy_Keese_Fly"}, kChannelSession);
  REQUIRE(messages_to<EnemySound>(h, 2).size() == 1);
  CHECK(messages_to<EnemySound>(h, 2).front().player_number == 1);
  CHECK(messages_to<EnemySound>(h, 2).front().id.value == 77);
  CHECK(messages_to<EnemySound>(h, 3).empty());
  // A chat line or an emote is still everyone's.
  h.receive(1, Emote{0, 1}, kChannelSession);
  CHECK(messages_to<Emote>(h, 3).size() == 1);
}

TEST_CASE("a player's newest Navi state is given to a player who comes into its place (build-sync-net-lanes-0144 P1)") {
  ObjectHarness h;
  h.receive(1, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.receive(3, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  NaviState s;
  s.type = kNaviAttentionEnemy;
  s.flags = kNaviLockingOn;
  h.receive(1, s, kChannelPlayerSamples);
  CHECK(messages_to<NaviState>(h, 3).empty());  // another place
  h.clear();
  h.receive(3, sample_in("KokiriForest"), kChannelPlayerSamples);
  const auto got = messages_to<NaviState>(h, 3);
  REQUIRE(got.size() == 1);
  CHECK(got.front().player_number == 1);
  CHECK(got.front().type == kNaviAttentionEnemy);
  CHECK(got.front().flags == kNaviLockingOn);
  CHECK(h.session.stats().navi_replayed == 1);
  // Its own place again: nothing new (it came in no other place).
  h.clear();
  h.receive(3, sample_in("KokiriForest"), kChannelPlayerSamples);
  CHECK(messages_to<NaviState>(h, 3).empty());
}

TEST_CASE("an event ring goes to the sender's scene less the server's own drops (build-sync-net-lanes-0144 P1)") {
  ObjectHarness h;
  h.receive(1, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.receive(2, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.receive(3, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  GrassCut g;
  g.scene = "KokiriForest";
  g.position = {1.0f, 2.0f, 3.0f};
  g.radius = 1.0f;
  h.receive(1, g, kChannelSession);
  h.receive(1, g, kChannelSession);  // the same cut again: kept back on purpose
  DoorPlay d;
  d.placement = 1;
  d.command = 2;
  h.receive(1, d, kChannelSession);
  CHECK(messages_to<GrassCut>(h, 2).size() == 1);
  h.clear();
  h.receive(1, EventRing{0, {{0, 4}, {1, 3}}}, kChannelSession);
  const auto got = messages_to<EventRing>(h, 2);
  REQUIRE(got.size() == 1);
  CHECK(got.front().player_number == 1);
  REQUIRE(got.front().lanes.size() == 2);
  CHECK(got.front().lanes[0] == RingCount{0, 4});
  CHECK(got.front().lanes[1] == RingCount{1, 2});  // 3 sent, 1 never meant to arrive
  CHECK(messages_to<EventRing>(h, 3).empty());
  CHECK(messages_to<EventRing>(h, 1).empty());
}

// fix-public-kick-ban-0144: relayed guests are all 127.0.0.1; the relay link's source tag tells them apart.
namespace {
constexpr std::uint32_t kLoopback = 0x0100007F;  // 127.0.0.1 in ENet's memory order
// A fake relay link: the ports 40000 to 49999 are relayed guests, one source per hundred ports (a guest that comes
// back from a new port in the same hundred is the same guest); other ports have none (an old relay, the host's game).
void fake_relay(Harness& h) {
  h.session.set_relay_source([](std::uint16_t port) -> std::optional<std::array<std::uint8_t, 16>> {
    if (port < 40000 || port > 49999) return std::nullopt;
    std::array<std::uint8_t, 16> tag{};
    tag[0] = static_cast<std::uint8_t>(port / 100);
    tag[1] = 0x5a;
    return tag;
  });
}
std::optional<Refused> join_relayed(Harness& h, ConnectionId id, const std::string& name,
                                    std::optional<std::uint8_t> key, std::uint16_t port) {
  REQUIRE(h.session.connected(id, h.now, kLoopback, port));
  h.collect();
  if (key) h.player_keys[id] = key_of(*key);
  h.receive(id, hello_from(name), kChannelSession);
  const auto refused = all_to<Refused>(h, id);
  if (!refused.empty()) return refused.front();
  REQUIRE_FALSE(all_to<Welcome>(h, id).empty());
  return std::nullopt;
}
SessionConfig public_config() {
  SessionConfig c;
  c.public_game = true;
  return c;
}
}  // namespace

TEST_CASE("lobby: a ban holds a relayed guest by its relay source, whatever key or name it comes back with") {
  Harness h;
  fake_relay(h);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_relayed(h, 2, "Grief", 2, 40001));
  REQUIRE_FALSE(join_relayed(h, 3, "Friend", 3, 40101));
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  CHECK(h.session.player_count() == 2);
  h.clear();
  // A new key and name from the same guest (a new port): still out.
  CHECK(join_relayed(h, 4, "Grief2", 4, 40002) == Refused{RefuseReason::banned});
  h.clear();
  // Another relayed guest (all are 127.0.0.1): in. The friend already in stays.
  CHECK_FALSE(join_relayed(h, 5, "Saria", 5, 40201));
  CHECK(h.session.player_count() == 3);
  CHECK(h.session.stats().lobby_banned == 1);
  // An old relay (no source): today's rule, by key only; 127.0.0.1 is never banned.
  CHECK_FALSE(join_relayed(h, 6, "Old", 6, 30000));
}

TEST_CASE("public game: a kick holds the player out for kick_hold_us under a new key and name, others get in") {
  Harness h(public_config());
  fake_relay(h);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_relayed(h, 2, "Grief", 2, 40001));
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::kick, 2}, kChannelSession);
  CHECK(h.session.player_count() == 1);
  h.clear();
  CHECK(join_relayed(h, 3, "Grief2", 3, 40002) == Refused{RefuseReason::kicked});   // same source, new key
  h.clear();
  CHECK(join_relayed(h, 4, "Grief", 2, 41001) == Refused{RefuseReason::kicked});    // same key, new source
  h.clear();
  CHECK_FALSE(join_relayed(h, 5, "Saria", 5, 40201));
  CHECK(h.session.stats().kick_held == 2);
  // The hold runs out: back in.
  h.run(600'000'000);
  h.clear();
  CHECK_FALSE(join_relayed(h, 6, "Grief", 2, 40003));
}

TEST_CASE("private game: a kick is not held (the player may join again at once)") {
  Harness h;
  fake_relay(h);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_relayed(h, 2, "Zelda", 2, 40001));
  h.receive(1, LobbyAction{LobbyActionKind::kick, 2}, kChannelSession);
  h.clear();
  CHECK_FALSE(join_relayed(h, 3, "Zelda", 2, 40002));
  CHECK(h.session.stats().kick_held == 0);
}

TEST_CASE("public game: a joiner without a player key is refused (no_player_key), the first player in hosts") {
  Harness h(public_config());
  fake_relay(h);
  CHECK_FALSE(join_relayed(h, 1, "Link", std::nullopt, 30000));
  CHECK(join_relayed(h, 2, "Nokey", std::nullopt, 40001) == Refused{RefuseReason::no_player_key});
  CHECK(h.session.stats().keyless_refused == 1);
  CHECK_FALSE(join_relayed(h, 3, "Keyed", 3, 40101));
}

TEST_CASE("join password: wrong guesses from one relayed guest block that guest only, not every relayed player") {
  Harness h(with_password("hunter2"));
  fake_relay(h);
  ConnectionId next = 1;
  for (int i = 0; i < 5; ++i) {
    const ConnectionId id = next++;
    REQUIRE(h.session.connected(id, h.now, kLoopback, static_cast<std::uint16_t>(40001 + i)));
    h.collect();
    h.clear();
    h.receive(id, hello_from("Ganon"), kChannelSession);
    auto challenge = only_message_to<JoinChallenge>(h, id);
    REQUIRE(challenge);
    h.receive(id, JoinProof{h.proof("guess" + std::to_string(i), challenge->nonce)}, kChannelSession);
  }
  CHECK(h.session.stats().bad_password == 5);
  CHECK(h.session.wrong_guess_addresses() == 1);
  CHECK_FALSE(h.session.connected(next++, h.now, kLoopback, 40009));  // the guesser, from a new port
  CHECK(h.session.stats().password_blocked == 1);
  CHECK(h.session.connected(next++, h.now, kLoopback, 40101));        // another relayed player
}


// design-lobby-sections-0144 phase 2: Steam guests are all 127.0.0.1 too; the host's Steam link names each one's port with
// its Steam member id (set_steam_member), and the session tags it "m:" + a salted hash of that id.
TEST_CASE("lobby: a ban holds a Steam guest by its Steam member, whatever key, name or port it comes back with") {
  Harness h;
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  h.session.set_steam_member(50001, 777);
  h.session.set_steam_member(50002, 888);
  REQUIRE_FALSE(join_relayed(h, 2, "Grief", 2, 50001));
  REQUIRE_FALSE(join_relayed(h, 3, "Friend", 3, 50002));
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  CHECK(h.session.player_count() == 2);
  h.clear();
  h.session.set_steam_member(50003, 777);   // (the same Steam player through a new link port)
  CHECK(join_relayed(h, 4, "Grief2", 4, 50003) == Refused{RefuseReason::banned});
  h.clear();
  h.session.set_steam_member(50004, 999);   // another Steam player: in
  CHECK_FALSE(join_relayed(h, 5, "Saria", 5, 50004));
  h.clear();
  CHECK_FALSE(join_relayed(h, 6, "Split", 6, 30000));   // an unnamed 127.0.0.1 port (this PC's split screen): in
  CHECK(h.session.player_count() == 4);
}

TEST_CASE("public game: a kick holds a Steam guest out under a new key and name") {
  Harness h(public_config());
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  h.session.set_steam_member(50001, 777);
  REQUIRE_FALSE(join_relayed(h, 2, "Grief", 2, 50001));
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::kick, 2}, kChannelSession);
  h.clear();
  h.session.set_steam_member(50002, 777);
  CHECK(join_relayed(h, 3, "Grief2", 3, 50002) == Refused{RefuseReason::kicked});
  h.clear();
  h.session.set_steam_member(50003, 888);
  CHECK_FALSE(join_relayed(h, 4, "Saria", 4, 50003));
}

TEST_CASE("join password: wrong guesses from one Steam guest block that Steam player only, not every Steam guest or this PC") {
  Harness h(with_password("hunter2"));
  ConnectionId next = 1;
  for (int i = 0; i < 5; ++i) {
    const ConnectionId id = next++;
    const auto port = static_cast<std::uint16_t>(50001 + i);
    h.session.set_steam_member(port, 777);   // (one guesser, a new link port each try)
    REQUIRE(h.session.connected(id, h.now, kLoopback, port));
    h.collect();
    h.clear();
    h.receive(id, hello_from("Ganon"), kChannelSession);
    auto challenge = only_message_to<JoinChallenge>(h, id);
    REQUIRE(challenge);
    h.receive(id, JoinProof{h.proof("guess" + std::to_string(i), challenge->nonce)}, kChannelSession);
  }
  CHECK(h.session.stats().bad_password == 5);
  CHECK(h.session.wrong_guess_addresses() == 1);
  h.session.set_steam_member(50009, 777);
  CHECK_FALSE(h.session.connected(next++, h.now, kLoopback, 50009));   // the guesser, from a new port
  CHECK(h.session.stats().password_blocked == 1);
  h.session.set_steam_member(50010, 888);
  CHECK(h.session.connected(next++, h.now, kLoopback, 50010));         // another Steam guest
  CHECK(h.session.connected(next++, h.now, kLoopback, 30000));         // this PC's own game (no tag)
}

TEST_CASE("Steam guest: a port named only after the first datagram is tagged at the password proof") {
  Harness h(with_password("hunter2"));
  ConnectionId next = 10;
  for (int i = 0; i < 5; ++i) {   // (the PEER line comes late: each try is tagged at its proof, not at connect)
    const ConnectionId id = next++;
    const auto port = static_cast<std::uint16_t>(50101 + i);
    REQUIRE(h.session.connected(id, h.now, kLoopback, port));
    h.session.set_steam_member(port, 777);
    h.collect();
    h.clear();
    h.receive(id, hello_from("Ganon"), kChannelSession);
    auto challenge = only_message_to<JoinChallenge>(h, id);
    REQUIRE(challenge);
    h.receive(id, JoinProof{h.proof("guess" + std::to_string(i), challenge->nonce)}, kChannelSession);
  }
  h.session.set_steam_member(50120, 777);
  CHECK_FALSE(h.session.connected(next++, h.now, kLoopback, 50120));   // the m: block holds it
  CHECK(h.session.connected(next++, h.now, kLoopback, 30000));         // this PC's games are never blocked by it
}

// fix-public-automod-0144: the server moderates a public or dedicated game by itself.
namespace {
std::vector<std::string> server_lines(const Harness& h, ConnectionId id) {
  std::vector<std::string> out;
  for (const Chat& c : all_to<Chat>(h, id)) {
    if (c.player_number == kPlayerSelf) out.push_back(c.text);
  }
  return out;
}
bool said(const Harness& h, ConnectionId id, const std::string& part) {
  for (const std::string& line : server_lines(h, id)) {
    if (line.find(part) != std::string::npos) return true;
  }
  return false;
}
SessionConfig dedicated_public_config() {
  SessionConfig c = public_config();
  c.dedicated = true;
  return c;
}
// design-bot-flood-0144: a vote counts after 5 minutes in the game; the vote tests join and vote at once.
SessionConfig votes_at_once(SessionConfig c) {
  c.vote_min_in_us = 0;
  return c;
}
}  // namespace

TEST_CASE("automod: a flood of refused host-only messages gets the game kicked by the server, and held out") {
  Harness h(public_config());
  fake_relay(h);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_relayed(h, 2, "Grief", 2, 40001));
  REQUIRE_FALSE(join_relayed(h, 3, "Saria", 3, 40101));
  h.clear();
  for (int i = 0; i < 19; ++i) h.receive(2, BossAlive{0, 0x0020, 0x0020}, kChannelProgress);
  h.run(250'000);
  CHECK(h.session.player_count() == 3);  // 19: not yet
  h.receive(2, BossAlive{0, 0x0020, 0x0020}, kChannelProgress);
  h.run(250'000);
  CHECK(h.session.player_count() == 2);
  CHECK(h.session.stats().auto_kicks == 1);
  CHECK(said(h, 1, "Grief was kicked by the server (too many refused host-only messages)"));
  CHECK(said(h, 2, "you were kicked by the server (too many refused host-only messages)"));   // (its own why)
  CHECK(said(h, 3, "Grief was kicked by the server"));
  REQUIRE_FALSE(all_to<Refused>(h, 2).empty());
  CHECK(all_to<Refused>(h, 2).front().reason == RefuseReason::kicked);
  h.clear();
  CHECK(join_relayed(h, 4, "Grief2", 4, 40002) == Refused{RefuseReason::kicked});  // held out
}

TEST_CASE("automod: refusals spread out over minutes, or in a private game, kick nobody") {
  {
    Harness h(public_config());
    REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
    REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2));
    for (int i = 0; i < 40; ++i) {
      h.receive(2, BossAlive{0, 0x0020, 0x0020}, kChannelProgress);
      h.now += 4'000'000;  // one every 4 s: 15 a minute (no ticks: the silent host would time out)
    }
    h.session.tick(h.now);
    h.collect();
    CHECK(h.session.stats().auto_kicks == 0);
    CHECK(all_to<Refused>(h, 2).empty());
  }
  Harness h;
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2));
  for (int i = 0; i < 40; ++i) h.receive(2, BossAlive{0, 0x0020, 0x0020}, kChannelProgress);
  h.run(250'000);
  CHECK(h.session.player_count() == 2);
}

TEST_CASE("automod: a public game's player whose mods change mid-game is kicked, hashes found later are no change") {
  Harness h(public_config());
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2));
  ModHash known{};
  known[0] = 7;
  h.receive(2, ModList{0, {ModEntry{"skins", "2", {}}}}, kChannelSession);
  h.receive(2, ModList{0, {ModEntry{"skins", "2", known}}}, kChannelSession);  // its hash found: fine
  h.run(250'000);
  CHECK(h.session.player_count() == 2);
  h.clear();
  h.receive(2, ModList{0, {ModEntry{"skins", "2", known}, ModEntry{"spawner", "1", {}}}}, kChannelSession);
  CHECK(all_to<ModList>(h, 1).empty());  // not relayed
  h.run(250'000);
  CHECK(h.session.player_count() == 1);
  CHECK(said(h, 1, "Zelda was kicked by the server (changed its mods mid-game)"));
}

TEST_CASE("automod: a mid-game mod change that makes the list the host's (the mods gate's ask) is not kicked") {
  Harness h(public_config());
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2));
  h.receive(1, ModList{0, {ModEntry{"skins", "3", {}}}}, kChannelSession);
  h.receive(2, ModList{0, {ModEntry{"skins", "2", {}}}}, kChannelSession);
  h.receive(2, ModList{0, {ModEntry{"skins", "3", {}}}}, kChannelSession);  // now the host's
  h.run(250'000);
  CHECK(h.session.player_count() == 2);
  CHECK(h.session.stats().auto_kicks == 0);
  h.receive(2, ModList{0, {ModEntry{"skins", "3", {}}, ModEntry{"spawner", "1", {}}}}, kChannelSession);
  h.run(250'000);
  CHECK(h.session.player_count() == 1);  // away from the host's again: kicked
}

// The guest's half is CoopModShare::WithLooks: a looks-only mod it adds once it sees that a host before 0.15.2 lists it.
TEST_CASE("automod: a Link model mod added to match an older host's list goes with no hash, or the player is kicked") {
  ModEntry hosts{"tunic", "", {}}, guests = hosts;
  hosts.hash[0] = 1;
  guests.hash[0] = 2;
  mark_hash_way(hosts.hash);
  mark_hash_way(guests.hash, kHashWayModels);
  for (const bool hashed : {false, true}) {
    CAPTURE(hashed);
    Harness h(public_config());
    REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
    REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2));
    h.receive(1, ModList{0, {hosts}}, kChannelSession);
    h.receive(2, ModList{0, {}}, kChannelSession);
    h.receive(2, ModList{0, {hashed ? guests : ModEntry{"tunic", "", {}}}}, kChannelSession);
    h.run(250'000);
    CHECK(h.session.stats().auto_kicks == (hashed ? 1 : 0));
  }
}

TEST_CASE("votekick: a majority of the other games kicks the player, held out, the line goes to everyone") {
  Harness h(votes_at_once(public_config()));
  fake_relay(h);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_relayed(h, 2, "Saria", 2, 40001));
  REQUIRE_FALSE(join_relayed(h, 3, "Darunia", 3, 40101));
  REQUIRE_FALSE(join_relayed(h, 4, "Grief", 4, 40201));
  h.clear();
  h.receive(2, Chat{0, "/votekick 4"}, kChannelSession);
  // Never relayed as a line; everyone (the target too) is told.
  for (ConnectionId id : {1u, 3u, 4u}) {
    for (const Chat& c : all_to<Chat>(h, id)) CHECK(c.player_number == kPlayerSelf);
  }
  CHECK(said(h, 1, "Saria started a vote to kick Grief: 1 of 2 votes"));
  CHECK(said(h, 4, "started a vote to kick Grief"));
  CHECK(h.session.player_count() == 4);
  h.receive(2, Chat{0, "/votekick Grief"}, kChannelSession);
  CHECK(said(h, 2, "your vote is in already"));
  h.clear();
  h.receive(3, Chat{0, "/VOTEKICK grief"}, kChannelSession);
  CHECK(h.session.player_count() == 3);
  CHECK(said(h, 1, "Grief was voted out (2 of 2 votes)"));
  CHECK(said(h, 1, "Grief was kicked by a vote"));
  CHECK(h.session.stats().votes_started == 1);
  CHECK(h.session.stats().votes_passed == 1);
  h.clear();
  CHECK(join_relayed(h, 5, "Grief", 5, 40202) == Refused{RefuseReason::kicked});
}

TEST_CASE("votekick: games from one source are one vote, so a griefer and its second game cannot vote a player out") {
  Harness h(votes_at_once(public_config()));
  fake_relay(h);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_relayed(h, 2, "Darunia", 2, 40101));
  REQUIRE_FALSE(join_relayed(h, 3, "Grief", 3, 40201));
  REQUIRE_FALSE(join_relayed(h, 4, "Grief2", 4, 40205));  // the same PC (same relay source), another key
  h.clear();
  h.receive(3, Chat{0, "/votekick 2"}, kChannelSession);
  CHECK(said(h, 1, "Grief started a vote to kick Darunia: 1 of 2 votes"));
  h.receive(4, Chat{0, "/votekick 2"}, kChannelSession);
  CHECK(h.session.player_count() == 4);  // still 1 of 2: its second game is no second vote
  CHECK(h.session.stats().votes_passed == 0);
  h.receive(1, Chat{0, "/votekick 2"}, kChannelSession);
  CHECK(h.session.player_count() == 3);  // another source agrees: out
}

TEST_CASE("votekick: the host's game, your own game, too few players, a private game and a second start are refused") {
  {
    Harness h(votes_at_once(public_config()));
    REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
    REQUIRE_FALSE(join_keyed(h, 2, "Saria", 2));
    h.clear();
    h.receive(2, Chat{0, "/votekick 1"}, kChannelSession);
    CHECK(said(h, 2, "the host's game cannot be voted out"));
    h.receive(2, Chat{0, "/votekick 2"}, kChannelSession);
    CHECK(said(h, 2, "that is your own game"));
    CHECK(server_lines(h, 1).empty());               // a refused vote is told to its voter alone
    REQUIRE_FALSE(join_keyed(h, 3, "Darunia", 3));
    h.clear();
    h.receive(2, Chat{0, "/votekick 3"}, kChannelSession);
    CHECK(said(h, 1, "Saria started a vote to kick Darunia: 1 of 2 votes"));   // Link and Saria may vote
  }
  {
    Harness h(votes_at_once(dedicated_public_config()));
    REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
    REQUIRE_FALSE(join_keyed(h, 2, "Saria", 2));
    h.clear();
    h.receive(2, Chat{0, "/votekick 1"}, kChannelSession);
    CHECK(said(h, 2, "at least 2 other players"));
  }
  {
    Harness h(votes_at_once(public_config()));
    for (ConnectionId id = 1; id <= 5; ++id) {
      REQUIRE_FALSE(join_keyed(h, id, "P" + std::to_string(id), static_cast<std::uint8_t>(id)));
    }
    h.clear();
    h.receive(2, Chat{0, "/votekick 4"}, kChannelSession);
    CHECK(said(h, 1, "1 of 3 votes"));   // 4 other games: 3 needed
    h.receive(2, Chat{0, "/votekick 5"}, kChannelSession);
    CHECK(said(h, 2, "you started a vote a short while ago"));
    CHECK(h.session.stats().votes_refused == 1);
    // The vote runs out after 60 s.
    h.clear();
    h.now += 61'000'000;
    h.session.tick(h.now);
    h.collect();
    CHECK(said(h, 1, "the vote to kick P4 ran out"));
  }
  Harness h;  // a private game: the host kicks
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Saria", 2));
  REQUIRE_FALSE(join_keyed(h, 3, "Darunia", 3));
  h.clear();
  h.receive(2, Chat{0, "/votekick 3"}, kChannelSession);
  CHECK(said(h, 2, "/votekick is for public games"));
  CHECK(all_to<Chat>(h, 1).empty());
  CHECK(h.session.player_count() == 3);
}

TEST_CASE("votekick: in the dedicated official game the progress host can be voted out too") {
  Harness h(votes_at_once(dedicated_public_config()));
  for (ConnectionId id = 1; id <= 3; ++id) {
    REQUIRE_FALSE(join_keyed(h, id, "P" + std::to_string(id), static_cast<std::uint8_t>(id)));
  }
  h.clear();
  h.receive(2, Chat{0, "/votekick 1"}, kChannelSession);
  h.receive(3, Chat{0, "/votekick 1"}, kChannelSession);
  CHECK(h.session.player_count() == 2);
  CHECK(said(h, 2, "P1 was voted out (2 of 2 votes)"));
}

// design-bot-flood-0144: the join guard, slow mode, /kicknew and the votes' 5 minutes.
namespace {
// Port 40000 + 100 * source + n: game n of that relayed source (fake_relay).
std::uint16_t port_of(int source, int n = 0) { return static_cast<std::uint16_t>(40000 + 100 * source + n); }
std::optional<Refused> new_player(Harness& h, ConnectionId id, int source, int n = 0) {
  h.clear();
  return join_relayed(h, id, "N" + std::to_string(id), static_cast<std::uint8_t>(id), port_of(source, n));
}
const Refused kFull{RefuseReason::server_full};
// The clock alone (no ticks: silent test games would time out).
void later(Harness& h, std::uint64_t seconds) { h.now += seconds * 1'000'000; }
constexpr std::uint32_t kStreet = 0x017100CB;   // 203.0.113.1 in ENet's memory order
}  // namespace

TEST_CASE("join guard: a 4th game from one source is turned away, another source gets in, a private game has no rule") {
  for (const bool dedicated : {false, true}) {
    Harness h(dedicated ? dedicated_public_config() : public_config());
    fake_relay(h);
    REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
    for (int n = 0; n < 3; ++n) CHECK_FALSE(new_player(h, 2 + static_cast<ConnectionId>(n), 1, n));
    later(h, 61);
    CHECK(new_player(h, 5, 1, 3) == kFull);
    CHECK(h.session.stats().joins_source_full == 1);
    CHECK_FALSE(new_player(h, 6, 2));
    h.session.disconnected(2, h.now);   // one of the three leaves: its place is free
    h.collect();
    CHECK_FALSE(new_player(h, 7, 1, 4));
    CHECK(h.session.player_count() == 5);
  }
  Harness h;
  fake_relay(h);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  for (int n = 0; n < 12; ++n) CHECK_FALSE(new_player(h, 2 + static_cast<ConnectionId>(n), 1, n));
  CHECK(h.session.stats().joins_source_full + h.session.stats().joins_paced == 0);
}

TEST_CASE("join guard: one source that leaves and comes back does not use up the pace for everyone") {
  Harness h(public_config());
  fake_relay(h);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  for (int n = 0; n < 3; ++n) {
    const ConnectionId id = 2 + static_cast<ConnectionId>(n);
    CHECK_FALSE(new_player(h, id, 1, n));
    h.session.disconnected(id, h.now);
    h.collect();
  }
  CHECK(new_player(h, 5, 1, 3) == kFull);
  CHECK_FALSE(new_player(h, 6, 2));
  later(h, 61);
  CHECK_FALSE(new_player(h, 7, 1, 4));
}

TEST_CASE("join guard: direct games count by address, the host's network and a guest without a tag have no source rule") {
  Harness h(public_config());
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  for (ConnectionId id = 2; id <= 4; ++id) CHECK_FALSE(join_keyed(h, id, "S" + std::to_string(id), static_cast<std::uint8_t>(id), kStreet));
  h.clear();
  CHECK(join_keyed(h, 5, "S5", 5, kStreet) == kFull);
  constexpr std::uint32_t kLan = 0x3201A8C0;   // 192.168.1.50
  for (ConnectionId id = 6; id <= 14; ++id) CHECK_FALSE(join_keyed(h, id, "L" + std::to_string(id), static_cast<std::uint8_t>(id), kLan));
  Harness old(public_config());   // (an old relay: no tags)
  REQUIRE_FALSE(join_keyed(old, 1, "Link", 1));
  for (ConnectionId id = 2; id <= 7; ++id) CHECK_FALSE(join_relayed(old, id, "R" + std::to_string(id), static_cast<std::uint8_t>(id), 40001));
  old.clear();
  CHECK(join_relayed(old, 8, "R8", 8, 40001) == kFull);   // (the pace holds for them)
  CHECK(old.session.stats().joins_paced == 1);
}

TEST_CASE("join guard: 8 friends right after a host opens: 6 in at once, the last two within the minute, no slow mode") {
  Harness h(public_config());
  fake_relay(h);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  for (ConnectionId id = 2; id <= 7; ++id) CHECK_FALSE(new_player(h, id, static_cast<int>(id)));
  CHECK(new_player(h, 8, 8) == kFull);
  CHECK(new_player(h, 9, 9) == kFull);
  CHECK(h.session.stats().joins_paced == 2);
  later(h, 59);
  CHECK(new_player(h, 10, 8) == kFull);
  later(h, 1);
  CHECK_FALSE(new_player(h, 11, 8));
  CHECK_FALSE(new_player(h, 12, 9));
  CHECK(h.session.stats().slow_modes == 0);
  CHECK(h.session.player_count() == 9);
}

TEST_CASE("join guard: slow mode starts at 20 sources, not at 20 tries from one, lets one in a minute, and ends") {
  Harness h(dedicated_public_config());
  fake_relay(h);
  ConnectionId id = 1;
  for (; id <= 6; ++id) REQUIRE_FALSE(new_player(h, id, static_cast<int>(id)));
  for (int n = 0; n < 22; ++n) CHECK(new_player(h, ++id, 20, n) == kFull);
  CHECK(h.session.stats().slow_modes == 0);
  CHECK(h.session.admin("/newcomers", h.now).find("slow mode: off") != std::string::npos);
  for (int source = 21; source <= 38; ++source) CHECK(new_player(h, ++id, source) == kFull);
  CHECK(h.session.stats().slow_modes == 0);
  CHECK(new_player(h, ++id, 39) == kFull);   // the 20th
  CHECK(h.session.stats().slow_modes == 1);
  CHECK(said(h, 1, "Many new players are joining at once. New players are let in slowly for a while."));
  CHECK(h.session.admin("/newcomers", h.now).find("slow mode: on for 10 more minutes") != std::string::npos);
  later(h, 61);
  CHECK_FALSE(new_player(h, ++id, 40));      // one a minute
  CHECK(new_player(h, ++id, 41) == kFull);
  later(h, 61);
  CHECK_FALSE(new_player(h, ++id, 41));      // 8 new players: half of 16
  later(h, 61);
  CHECK(new_player(h, ++id, 42) == kFull);
  h.session.disconnected(1, h.now);
  h.collect();
  CHECK_FALSE(new_player(h, ++id, 43));
  later(h, 600);
  for (int source = 44; source <= 49; ++source) CHECK_FALSE(new_player(h, ++id, source));   // over: the usual pace
  CHECK(h.session.stats().slow_modes == 1);
}

TEST_CASE("join guard: /newcomers auto ends slow mode") {
  Harness h(dedicated_public_config());
  fake_relay(h);
  for (ConnectionId id = 1; id <= 26; ++id) CHECK(new_player(h, id, static_cast<int>(id)).has_value() == (id > 6));
  CHECK(h.session.stats().slow_modes == 1);
  CHECK(h.session.admin("/newcomers auto", h.now).find("slow mode: off") != std::string::npos);
  later(h, 61);
  for (ConnectionId id = 27; id <= 32; ++id) CHECK_FALSE(new_player(h, id, static_cast<int>(id)));
}

TEST_CASE("join guard: 16 new players at once on an empty official server: all in after 2 minutes, no slow mode") {
  Harness h(dedicated_public_config());
  fake_relay(h);
  ConnectionId id = 0;
  for (int source = 1; source <= 16; ++source) CHECK(new_player(h, ++id, source).has_value() == (source > 6));
  later(h, 60);
  for (int source = 7; source <= 16; ++source) CHECK(new_player(h, ++id, source).has_value() == (source > 12));
  later(h, 60);
  for (int source = 13; source <= 16; ++source) CHECK_FALSE(new_player(h, ++id, source));
  CHECK(h.session.player_count() == 16);
  CHECK(h.session.stats().slow_modes == 0);
}

TEST_CASE("join guard: a known player, the host's own PC, a rejoin and a join the host let in skip every rule") {
  IdHost host;
  auto known = std::make_shared<KnownPlayers>(KnownPlayers::fresh(*day_of("2026-12-01")));
  for (std::uint32_t i = 0; i < kKnownMinutes; ++i) known->add_minute(p_of(host, 50), "Friend", *day_of("2026-12-10"));
  SessionConfig config = id_config(host);
  config.public_game = true;
  config.known_players = known;
  Harness h(config);
  fake_relay(h);
  REQUIRE_FALSE(join_id(h, 1, "Link", 1, 9, kOwnLoop));
  for (std::uint8_t n = 2; n <= 7; ++n) {
    REQUIRE_FALSE(join_id(h, n, "N" + std::to_string(n), n, static_cast<std::uint8_t>(n + 100), kLoopback, std::nullopt, port_of(n)));
  }
  h.clear();
  CHECK(join_id(h, 20, "Late", 20, 120, kLoopback, std::nullopt, port_of(20)) == kFull);
  CHECK_FALSE(join_id(h, 21, "Friend", 50, 121, kLoopback, std::nullopt, port_of(21)));
  CHECK(welcomed(h, 21));
  // (a second game with the friend's id is no known player)
  CHECK(join_id(h, 22, "Friend2", 50, 121, kLoopback, std::nullopt, port_of(22)) == kFull);
  CHECK_FALSE(join_id(h, 23, "Link2", 23, 9, kOwnLoop));   // another game on the host's PC
  CHECK(welcomed(h, 23));
  // A lost connection back with its token.
  const RejoinTokenBytes token = h.tokens.at(7);
  h.now += config.silence_timeout_us;
  h.session.disconnected(7, h.now);
  h.collect();
  h.clear();
  Harness::GameId g;
  g.secret.fill(7);
  h.game_ids[24] = g;
  h.connect(24, kLoopback, port_of(7, 1));
  h.receive(24, RejoinClaim{token}, kChannelSession);
  h.receive(24, hello_from("N7"), kChannelSession);
  CHECK(welcomed(h, 24));
}

TEST_CASE("join guard: with Approve joins the host is asked as before, and its yes is never turned away by the pace") {
  SessionConfig config = public_config();
  config.approve_joins = true;
  Harness h(config);
  fake_relay(h);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  for (ConnectionId id = 2; id <= 9; ++id) {
    h.player_keys[id] = key_of(static_cast<std::uint8_t>(id));
    h.connect(id, kLoopback, port_of(1, static_cast<int>(id)));   // all 8 from one source
    h.receive(id, hello_from("A" + std::to_string(id)), kChannelSession);
    REQUIRE(held_for_host(h, id));
    h.receive(1, JoinAllow{all_to<JoinKnock>(h, 1).back().knock, true, false}, kChannelSession);
    CHECK(welcomed(h, id));
    h.run(250'000);
  }
  CHECK(h.session.stats().joins_source_full + h.session.stats().joins_paced == 0);
  CHECK(h.session.player_count() == 9);
}

TEST_CASE("/kicknew: takes out the new players of the last N minutes, never the host, an admin or a known player") {
  IdHost host;
  auto known = std::make_shared<KnownPlayers>(KnownPlayers::fresh(*day_of("2026-12-01")));
  for (std::uint32_t i = 0; i < kKnownMinutes; ++i) known->add_minute(p_of(host, 50), "Friend", *day_of("2026-12-10"));
  for (const bool dedicated : {false, true}) {
    SessionConfig config = id_config(host, dedicated ? 0 : 9);
    config.public_game = true;
    config.dedicated = dedicated;
    config.known_players = known;
    Harness h(config);
    fake_relay(h);
    const auto join = [&](std::uint8_t n, std::uint8_t player) {
      return join_id(h, n, "N" + std::to_string(n), player, static_cast<std::uint8_t>(n + 100), kLoopback, std::nullopt, port_of(n));
    };
    const std::optional<Refused> first = dedicated ? join(1, 1) : join_id(h, 1, "Link", 1, 9, kOwnLoop);
    REQUIRE_FALSE(first);
    REQUIRE_FALSE(join(2, 2));
    later(h, 10 * 60);
    REQUIRE_FALSE(join(3, 50));
    REQUIRE_FALSE(join(4, 4));
    REQUIRE_FALSE(join(5, 5));
    const auto number = std::to_string(all_to<Welcome>(h, 1).front().player_number);
    if (dedicated) h.session.admin("/admin " + number, h.now);
    h.clear();
    h.receive(2, Chat{0, "/kicknew 5"}, kChannelSession);
    CHECK(said(h, 2, "/kicknew is for the host or an admin"));
    CHECK(h.session.player_count() == 5);
    h.receive(1, Chat{0, "/kicknew 99"}, kChannelSession);
    CHECK(said(h, 1, "(1 to 60)"));
    h.receive(1, Chat{0, "/kicknew 5"}, kChannelSession);
    CHECK(said(h, 1, "kicked 2 new players"));
    CHECK(h.session.player_count() == 3);
    CHECK(h.session.stats().kicked_new == 2);
    for (ConnectionId id : {4u, 5u}) CHECK(all_to<Refused>(h, id).front() == Refused{RefuseReason::kicked});
    h.clear();
    CHECK(join_id(h, 6, "Back", 6, 106, kLoopback, std::nullopt, port_of(4, 9)) == Refused{RefuseReason::kicked});
    // The console: the rest of the new ones, the host or the admin stays.
    CHECK(h.session.admin("/kicknew", h.now).find("1 to 60") != std::string::npos);
    CHECK(h.session.admin("/kicknew 60", h.now) == "kicked 1 new player");
    CHECK(h.session.player_count() == 2);
  }
  Harness h;
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Saria", 2));
  CHECK(h.session.admin("/kicknew 5", h.now).find("for public games") != std::string::npos);
  CHECK(h.session.player_count() == 2);
}

namespace {
// Game id's Link at x metres (a sample).
void stand(Harness& h, ConnectionId id, float x) {
  PlayerSample s;
  s.time = {h.now, static_cast<std::uint32_t>(h.now / 1000)};
  s.position = Vec3{x, 0.0f, 0.0f};
  h.receive(id, s, kChannelPlayerSamples);
}
}  // namespace

TEST_CASE("known players: 10 active minutes make a player known, 12 idle ones do not, so the guard and /kicknew reach it") {
  IdHost host;
  SessionConfig config = id_config(host, 0);
  config.public_game = true;
  config.dedicated = true;
  config.known_minute_us = 2'000'000;   // (a "minute" of 2 s: one chat line in each is within the chat rate)
  Harness h(config);
  fake_relay(h);
  const auto join = [&](std::uint8_t n, std::uint8_t player) {
    return join_id(h, n, "N" + std::to_string(n), player, static_cast<std::uint8_t>(n + 100), kLoopback, std::nullopt, port_of(n));
  };
  for (std::uint8_t n = 1; n <= 4; ++n) REQUIRE_FALSE(join(n, n));
  for (int minute = 0; minute < 13; ++minute) {
    stand(h, 1, 2.0f * static_cast<float>(minute));                // walks
    stand(h, 2, (minute % 2) == 0 ? 0.0f : 0.3f);                  // jitters in place
    h.receive(3, Chat{0, "hello"}, kChannelSession);               // stands and chats
    h.receive(4, Pong{h.now}, kChannelSession);                    // only there
    h.run(2'000'000);
  }
  CHECK(h.session.known_players().known(p_of(host, 1)));
  CHECK_FALSE(h.session.known_players().known(p_of(host, 2)));
  CHECK(h.session.known_players().known(p_of(host, 3)));
  CHECK_FALSE(h.session.known_players().known(p_of(host, 4)));
  // The pace is for the idle one's id, not for the known one's.
  for (const ConnectionId id : {1u, 2u}) h.session.disconnected(id, h.now);
  h.collect();
  for (std::uint8_t n = 11; n <= 12; ++n) REQUIRE_FALSE(join(n, n));
  h.clear();
  CHECK(join(13, 2) == kFull);
  CHECK_FALSE(join(14, 1));
  CHECK(h.session.admin("/kicknew 5", h.now) == "kicked 3 new players");   // (4, 11 and 12)
  CHECK(h.session.player_count() == 2);
}

TEST_CASE("idle seats: a full public game gives the longest idle new player's seat to a joiner, never otherwise") {
  for (const bool dedicated : {false, true}) {
    SessionConfig config = dedicated ? dedicated_public_config() : public_config();
    config.max_players = 4;
    Harness h(config);
    fake_relay(h);
    REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
    for (ConnectionId id = 2; id <= 4; ++id) REQUIRE_FALSE(new_player(h, id, static_cast<int>(id)));
    for (ConnectionId id = 1; id <= 4; ++id) stand(h, id, 0.0f);
    later(h, 60);
    if (dedicated) stand(h, 1, 5.0f);
    stand(h, 2, 5.0f);                                             // (idle from here: a minute less than 3)
    later(h, 539);
    stand(h, 4, 0.2f);                                             // (jitter)
    h.receive(4, Chat{0, "hi"}, kChannelSession);
    CHECK(new_player(h, 10, 10) == kFull);                         // full, nobody idle for 10 minutes yet
    CHECK(h.session.player_count() == 4);
    later(h, 61);
    stand(h, 2, 5.2f);
    CHECK(h.session.player_count() == 4);                          // idle, but nobody asks for the seat
    CHECK_FALSE(new_player(h, 11, 11));                            // 3 goes (2 is idle too, for less long)
    CHECK(all_to<Refused>(h, 3).front() == Refused{RefuseReason::kicked});
    CHECK(said(h, 3, "you were taken out: idle for 11 minutes, and the game is full"));
    CHECK(all_to<Refused>(h, 2).empty());
    CHECK(said(h, 2, "N3 was taken out: idle for 11 minutes, and the game is full"));
    CHECK(said(h, 3, "you were taken out: idle for 11 minutes, and the game is full"));   // (its own why: link_end.hpp)
    CHECK(h.session.player_count() == 4);
    CHECK(h.session.stats().idle_taken_out == 1);
    h.session.disconnected(11, h.now);
    h.collect();
    CHECK_FALSE(new_player(h, 12, 3, 1));                          // no hold: it may come back
  }
  SessionConfig config;   // a private game: never
  config.max_players = 2;
  Harness h(config);
  fake_relay(h);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(new_player(h, 2, 2));
  later(h, 3600);
  CHECK(new_player(h, 3, 3) == kFull);
  CHECK(h.session.player_count() == 2);
}

TEST_CASE("idle seats: the pace turns a joiner away before any idle player loses the seat, a split-screen player counts") {
  SessionConfig config = public_config();
  config.max_players = 4;
  config.new_joins_per_minute = 1;
  Harness h(config);
  fake_relay(h);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(new_player(h, 2, 2));
  h.receive(2, LocalJoin{1, "Seat"}, kChannelSession);
  later(h, 61);
  REQUIRE_FALSE(new_player(h, 3, 3));
  REQUIRE(h.session.player_count() == 4);
  later(h, 660);
  CHECK_FALSE(new_player(h, 4, 4));                                // 2 goes, its split-screen player with it
  CHECK(all_to<Refused>(h, 2).size() == 1);
  CHECK(h.session.player_count() == 3);
  h.receive(4, LocalJoin{1, "Seat4"}, kChannelSession);
  REQUIRE(h.session.player_count() == 4);
  CHECK(new_player(h, 5, 5) == kFull);                             // (3 is idle, but the pace is used up)
  CHECK(h.session.stats().idle_taken_out == 1);
  CHECK(h.session.player_count() == 4);
}

TEST_CASE("idle seats (review-0144-fp): a downed or watching new player never loses the seat") {
  SessionConfig config = public_config();
  config.max_players = 3;
  Harness h(config);
  fake_relay(h);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(new_player(h, 2, 2));
  REQUIRE_FALSE(new_player(h, 3, 3));
  for (ConnectionId id = 1; id <= 3; ++id) stand(h, id, 0.0f);
  later(h, 60);
  stand(h, 3, 5.0f);                                               // (2 is the longest idle)
  h.receive(2, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
  later(h, 660);
  CHECK_FALSE(new_player(h, 4, 4));                                // 3 goes, not the downed 2
  CHECK(all_to<Refused>(h, 3).front() == Refused{RefuseReason::kicked});
  CHECK(h.session.stats().idle_taken_out == 1);
  h.receive(4, DbnoStatus{0, DbnoState::spectating, 0, 0, 0}, kChannelSession);
  later(h, 660);
  CHECK(new_player(h, 5, 5) == kFull);                             // 2 and 4 are idle, but down or watching
  CHECK(h.session.player_count() == 3);
}

TEST_CASE("votekick (review-0144-fp): an admin's game votes at once, a fresh player's not") {
  IdHost host;
  SessionConfig config = id_config(host, 0);
  config.public_game = true;
  config.dedicated = true;
  Harness h(config);
  fake_relay(h);
  std::vector<std::string> numbers;
  for (std::uint8_t n = 1; n <= 4; ++n) {
    REQUIRE_FALSE(join_id(h, n, "N" + std::to_string(n), n, static_cast<std::uint8_t>(n + 100), kLoopback, std::nullopt,
                          port_of(n)));
    numbers.push_back(std::to_string(all_to<Welcome>(h, n).front().player_number));
  }
  REQUIRE(h.session.admin("/admin " + numbers[0], h.now) == "admin: done");
  REQUIRE(h.session.admin("/admin " + numbers[1], h.now) == "admin: done");
  h.clear();
  h.receive(3, Chat{0, "/votekick " + numbers[3]}, kChannelSession);
  CHECK(said(h, 3, "you can vote once you have been in this game for 5 minutes"));
  h.receive(1, Chat{0, "/votekick " + numbers[3]}, kChannelSession);
  CHECK(h.session.stats().votes_started == 1);                     // (the two admins count)
}

TEST_CASE("votekick: a player in for less than 5 minutes has no vote and is not counted, a known one votes at once") {
  Harness h(public_config());
  fake_relay(h);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(new_player(h, 2, 2));
  REQUIRE_FALSE(new_player(h, 3, 3));
  later(h, 300);
  for (ConnectionId id = 4; id <= 7; ++id) REQUIRE_FALSE(new_player(h, id, static_cast<int>(id)));   // 4 fresh bots
  h.clear();
  for (ConnectionId id = 4; id <= 7; ++id) h.receive(id, Chat{0, "/votekick 2"}, kChannelSession);
  CHECK(said(h, 4, "you can vote once you have been in this game for 5 minutes"));
  CHECK(h.session.stats().votes_started == 0);
  h.receive(1, Chat{0, "/votekick 7"}, kChannelSession);
  CHECK(said(h, 2, "1 of 2 votes"));   // (Link, N2 and N3 count)
  h.receive(2, Chat{0, "/votekick 7"}, kChannelSession);
  CHECK(h.session.player_count() == 6);
  // A lost connection that comes back with its token keeps its time in the game.
  const RejoinTokenBytes token = h.tokens.at(3);
  later(h, 15);
  h.session.disconnected(3, h.now);
  h.collect();
  h.player_keys[30] = key_of(3);
  h.connect(30, kLoopback, port_of(3, 1));
  h.receive(30, RejoinClaim{token}, kChannelSession);
  h.receive(30, hello_from("N3"), kChannelSession);
  h.clear();
  h.receive(30, Chat{0, "/votekick 4"}, kChannelSession);
  CHECK(said(h, 1, "N3 started a vote"));
}

TEST_CASE("lobby: the host's kick and ban are told to every game as a server line") {
  Harness h;
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Saria", 2));
  REQUIRE_FALSE(join_keyed(h, 3, "Grief", 3));
  h.clear();
  h.receive(1, LobbyAction{LobbyActionKind::ban, 3}, kChannelSession);
  CHECK(said(h, 1, "Grief was banned by the host"));
  CHECK(said(h, 2, "Grief was banned by the host"));
}

TEST_CASE("mods gate (public games, design-mods-match-host-0144): a player whose mods still differ after the grace is closed") {
  SessionConfig config;
  config.mods_gate = true;
  config.mods_grace_us = 20'000'000;
  config.silence_timeout_us = 600'000'000;  // (the test's games send no PONGs while the clock jumps)
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Mika");
  h.receive(1, ModList{0, {ModEntry{"chests", "1", {}}}}, kChannelSession);
  h.receive(2, ModList{0, {ModEntry{"chests", "1", {}}, ModEntry{"grief", "1", {}}}}, kChannelSession);  // a mod more
  h.receive(3, ModList{0, {ModEntry{"chests", "1", {}}}}, kChannelSession);                            // the same
  h.clear();
  h.now += 19'000'000;
  h.session.tick(h.now);
  h.collect();
  CHECK_FALSE(refused_of(h.to(2)));
  h.now += 1'000'000;
  h.session.tick(h.now);
  h.collect();
  const auto r = refused_of(h.to(2));
  REQUIRE(r);
  CHECK(r->reason == RefuseReason::mods_differ);
  // (told which mods and what to do, in the chat, before the REFUSED)
  CHECK(said(h, 2, "your mods differ from the host's, so this public game took you out:"));
  CHECK(said(h, 2, "grief 1: the host does not have it on: switch it off"));
  CHECK_FALSE(said(h, 2, "chests"));
  CHECK(server_lines(h, 3).empty());
  CHECK(std::find(h.dropped.begin(), h.dropped.end(), ConnectionId{2}) != h.dropped.end());
  CHECK_FALSE(refused_of(h.to(3)));   // the same mods stay
  CHECK_FALSE(refused_of(h.to(1)));   // the host is never checked
  CHECK(h.session.stats().mods_differ == 1);
  CHECK(h.session.player_count() == 2);
}

TEST_CASE("mods gate: a player who matches within the grace stays, and off (a private game) nobody is closed") {
  SessionConfig config;
  config.mods_gate = true;
  config.silence_timeout_us = 600'000'000;
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, ModList{0, {ModEntry{"chests", "1", {}}}}, kChannelSession);
  h.receive(2, ModList{0, {ModEntry{"chests", "2", {}}}}, kChannelSession);   // another version
  h.now += 10'000'000;
  h.session.tick(h.now);
  h.receive(2, ModList{0, {ModEntry{"chests", "1", {}}}}, kChannelSession);   // matched (its restart, rejoined)
  h.clear();
  h.now += 30'000'000;
  h.session.tick(h.now);
  h.collect();
  CHECK_FALSE(refused_of(h.to(2)));
  CHECK(h.session.player_count() == 2);
  // The host changes its mods: the grace starts again for everyone else.
  h.receive(1, ModList{0, {}}, kChannelSession);
  h.clear();
  h.now += config.mods_grace_us;
  h.session.tick(h.now);
  h.collect();
  REQUIRE(refused_of(h.to(2)));

  SessionConfig open;
  open.silence_timeout_us = 600'000'000;
  Harness p(open);
  p.join(1, "Link");
  p.join(2, "Zelda");
  p.receive(1, ModList{0, {ModEntry{"chests", "1", {}}}}, kChannelSession);
  p.receive(2, ModList{0, {}}, kChannelSession);
  p.clear();
  p.now += 60'000'000;
  p.session.tick(p.now);
  p.collect();
  CHECK_FALSE(refused_of(p.to(2)));
}

TEST_CASE("mods gate: the host's mod under another folder name stays in a public game (design-mods-in-multiplayer-0152)") {
  SessionConfig config;
  config.mods_gate = true;
  config.silence_timeout_us = 600'000'000;
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.join(3, "Mika");
  ModEntry swords{"big-swords", "", {}};
  swords.hash[0] = 7;
  ModEntry renamed = swords, other = swords;
  renamed.id = "bigswords-v2";
  other.id = "bigswords-v1";
  other.hash[0] = 8;
  h.receive(1, ModList{0, {swords}}, kChannelSession);
  h.receive(2, ModList{0, {renamed}}, kChannelSession);
  h.receive(3, ModList{0, {other}}, kChannelSession);   // renamed and other files: still differs
  h.clear();
  h.now += config.mods_grace_us;
  h.session.tick(h.now);
  h.collect();
  CHECK_FALSE(refused_of(h.to(2)));
  REQUIRE(refused_of(h.to(3)));
  CHECK(refused_of(h.to(3))->reason == RefuseReason::mods_differ);
  CHECK(h.session.player_count() == 2);
}

TEST_CASE("mods gate: a new host list gives a player who already differed its whole grace again") {
  SessionConfig config;
  config.mods_gate = true;
  config.mods_grace_us = 20'000'000;
  config.silence_timeout_us = 600'000'000;
  Harness h(config);
  h.join(1, "Link");
  h.join(2, "Zelda");
  h.receive(1, ModList{0, {ModEntry{"chests", "1", {}}}}, kChannelSession);
  h.receive(2, ModList{0, {ModEntry{"grief", "1", {}}}}, kChannelSession);   // differs from t0
  h.now += 15'000'000;
  h.session.tick(h.now);
  h.receive(1, ModList{0, {ModEntry{"hud", "1", {}}}}, kChannelSession);     // the host changes its mods at t0+15
  h.clear();
  h.now += 10'000'000;   // t0+25: past the first grace, inside the new one
  h.session.tick(h.now);
  h.collect();
  CHECK_FALSE(refused_of(h.to(2)));
  h.now += 10'000'000;   // t0+35: the new grace is over
  h.session.tick(h.now);
  h.collect();
  REQUIRE(refused_of(h.to(2)));
  CHECK(refused_of(h.to(2))->reason == RefuseReason::mods_differ);
}

// design-boss-owner-model-0144 P1a (SessionConfig::boss_one_owner): one owner per boss for the whole fight.
namespace {
SessionConfig one_owner_config() {
  SessionConfig config = quiet_config();
  config.boss_one_owner = true;
  return config;
}
bool any_line(const std::vector<std::string>& lines, const std::string& part) {
  return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
}
}  // namespace

TEST_CASE("design-boss-owner-model-0144 P1a: no boss takes a turn across 10 attack ends, the key off gives them back") {
  REQUIRE(SessionConfig{}.boss_one_owner);  // on by default
  for (const char* actor : {"Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_BongoBongo",
                            "Enemy_DungeonBoss_Twinrova", "Enemy_DungeonBoss_Ganondorf", "Enemy_IronKnuckle_Silver"}) {
    CAPTURE(actor);
    std::vector<std::string> lines;
    TableHarness h(actor, one_owner_config(), &lines);
    for (int i = 0; i < 10; ++i) {
      h.run(13 * kSecond);  // (past every row's least time, Twinrova's 12 s too)
      attack_ends(h, 1, 0, 11);
      h.run(250'000);
      CHECK(h.root_asks(1).empty());
    }
    CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
    CHECK(h.session.stats().boss_turns == 0);
    CHECK_FALSE(any_line(lines, "boss turns:"));
  }
  // The way back: Phantom Ganon's turn at his attack's end, as before.
  TableHarness off("Enemy_DungeonBoss_PhantomGanon", quiet_config());
  off.run(2 * kSecond);
  attack_ends(off, 1, 0, 11);  // (a quick first attack, the owner's own hit just now: it stays, as before)
  off.run(5 * kSecond);
  attack_ends(off, 1, 0, 11);
  off.run(250'000);
  CHECK(off.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
}

TEST_CASE("design-boss-owner-model-0144 P1a: an owner downed mid-attack keeps the boss until the attack ends or its cap") {
  {  // the attack ends: then to the other player
    std::vector<std::string> lines;
    TableHarness h("Enemy_DungeonBoss_PhantomGanon", one_owner_config(), &lines);
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, true)}, kChannelObjectSamples);
    h.run(250'000);
    h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
    h.run(2 * kSecond);
    CHECK(h.root_asks(1).empty());
    CHECK(h.session.stats().boss_kept_mid_attack > 0);
    CHECK(said(lines, "boss one owner: Enemy_DungeonBoss_PhantomGanon of player 1 attacks on in its owner's game "
                      "(downed): no hand-over until the attack ends"));
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, false)}, kChannelObjectSamples);
    h.run(500'000);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
  {  // an attack that never says it ended: at most attack_hold_max_us from its start
    const SessionConfig config = one_owner_config();
    TableHarness h("Enemy_DungeonBoss_Morpha", config);
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, true)}, kChannelObjectSamples);
    h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
    h.run(config.attack_hold_max_us - kSecond);
    CHECK(h.root_asks(1).empty());
    h.run(2 * kSecond);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
  {  // the key off: no busy wait for an attack (a roll and a stun only), at once
    TableHarness h("Enemy_DungeonBoss_PhantomGanon", quiet_config());
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, true)}, kChannelObjectSamples);
    h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
    h.run(500'000);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
  {  // a paused owner's boss stands still: no busy wait (its margin only)
    TableHarness h("Enemy_DungeonBoss_PhantomGanon", one_owner_config());
    h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, true)}, kChannelObjectSamples);
    h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
    h.run(3 * kSecond);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
}

TEST_CASE("design-boss-owner-model-0144 P1a: an owner that leaves mid-attack gives the boss on at once, and the fight line") {
  std::vector<std::string> lines;
  TableHarness h("Enemy_DungeonBoss_Ganondorf", one_owner_config(), &lines);
  h.receive(1, ObjectSample{0, placed(7), 0, attack_state(11, true)}, kChannelObjectSamples);
  h.run(250'000);
  h.session.disconnected(1, h.now);
  CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  for (int i = 0; i < 8; ++i) {  // the new owner fights on: its samples, past the fight line's 30 s
    h.receive(2, ObjectSample{0, placed(7), 1, attack_state(10 - i % 2, false)}, kChannelObjectSamples);
    h.run(5 * kSecond);
  }
  CHECK(any_line(lines, "one owner: hand-overs 1 (unfit 0, gone 1, stun 0, turns 0)"));
}

TEST_CASE("design-boss-owner-model-0144 P1a: the first-pick rules end when the fight begins (unready)") {
  const std::vector<ObjectId> ids{placed(7), placed(8), placed(9)};
  {  // one owner: an owner's game that says unready mid-fight keeps it
    TableHarness h("Enemy_DungeonBoss_Morpha", one_owner_config());
    h.run(kSecond);  // the fight began in its owner's game
    h.receive(1, turns_present("Field", ids, object_presence::unready), kChannelOwnership);
    h.run(2 * kSecond);
    CHECK(h.root_asks(1).empty());
    CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  }
  {  // the key off: to the ready game, as before (row 189 / boss-copy-b)
    TableHarness h("Enemy_DungeonBoss_Morpha", quiet_config());
    h.run(kSecond);
    h.receive(1, turns_present("Field", ids, object_presence::unready), kChannelOwnership);
    h.run(2 * kSecond);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
}

TEST_CASE("design-boss-owner-model-0144 P4: a boss's own parts follow its root's owner, a part mid-attack ends it first") {
  std::vector<std::string> lines;
  SessionConfig config = rotation_config(&lines);
  config.boss_one_owner = true;
  config.boss_parts_follow_root = true;
  RotationHarness h("Enemy_DungeonBoss_Morpha", true, true, config);
  REQUIRE(h.session.object_owner(placed(8)) == owned(1, 0));
  REQUIRE(h.session.object_owner(placed(9)) == owned(1, 0));
  for (int i = 0; i < 3; ++i) {  // its attack ends: no rotation, no even out (3 players, one holds both)
    h.run(5 * kSecond);
    h.part_attack_ends(1, placed(8), 0);
    h.run(250'000);
  }
  CHECK(h.asks() == 0);
  h.receive(1, ObjectSample{0, placed(9), 0, attack_state(3, true)}, kChannelObjectSamples);  // tentacle 9 grabs
  h.receive(1, PlayerStatus{0, status::paused}, kChannelSession);
  for (int i = 0; i < 16 && messages_to<HandoverAsk>(h, 1).empty(); ++i) h.run(250'000);  // unfit: paused 2 s
  std::optional<std::uint8_t> to;  // (the player number the root is asked to)
  for (const auto& a : messages_to<HandoverAsk>(h, 1)) {
    CHECK(a.id == placed(7));  // the root only: its parts wait for it
    to = a.to_player;
  }
  REQUIRE(to.has_value());
  h.receive(1, HandoverState{0, placed(7), 0, state_at(0, 11)}, kChannelOwnership);
  REQUIRE(h.session.object_owner(placed(7)) == owned(*to, 1));
  h.clear();
  h.run(500'000);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(8), 0, *to}});  // 9 still grabs
  h.receive(1, HandoverState{0, placed(8), 0, state_at(0, 3)}, kChannelOwnership);
  CHECK(h.session.object_owner(placed(8)) == owned(*to, 1));
  h.clear();
  h.receive(1, ObjectSample{0, placed(9), 0, attack_state(3, false)}, kChannelObjectSamples);  // its grab ends
  h.run(500'000);
  CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(9), 0, *to}});
  CHECK(any_line(lines, "(follows its root's owner)"));
}

// Steam guest links (design-steam-relay-0144 phase 5, design-direct-links-0142 r4): only two guests who both came
// through the host's Steam link (its PEER ports) are offered a link, by Steam member id; nobody else ever is.
namespace {
constexpr std::uint64_t kMemberA = 0x0110000100000a0aull;
constexpr std::uint64_t kMemberB = 0x0110000100000b0bull;

struct SteamRoom {
  std::vector<std::string> logs;
  Harness h;
  explicit SteamRoom(bool fourth_relay) : h(config(logs)) {
    const std::uint32_t loopback = enet_address(127, 0, 0, 1);
    h.join(1, "Host", loopback, 41000);     // the host's own game: 127.0.0.1, not a Steam port
    h.join(2, "Ann", loopback, 52001);      // Steam guests: the helper's ports
    h.join(3, "Bob", loopback, 52002);
    if (fourth_relay) {
      h.join(4, "Rel", loopback, 52003);    // a relay-room guest: 127.0.0.1 too, a port the helper never named
    } else {
      h.join(4, "Dir", enet_address(25, 1, 2, 3), 40404);   // a direct guest
    }
    h.session.set_steam_member(52001, kMemberA);
    h.session.set_steam_member(52002, kMemberB);
    for (ConnectionId id = 1; id <= 4; ++id) h.receive(id, sample_at("Field", 0.0f), kChannelPlayerSamples);
    h.run(250'000);
    const auto offers = messages_to<PeerOffer>(h, 2);
    if (offers.size() == 1) link_ = offers[0].link;
  }
  std::uint16_t link_ = 0;
  static SessionConfig config(std::vector<std::string>& logs) {
    SessionConfig c;
    c.log = [&logs](const std::string& line) { logs.push_back(line); };
    return c;
  }
  std::uint16_t link() const {
    REQUIRE(link_ != 0);
    return link_;
  }
  void up(ConnectionId id, std::uint8_t other, bool on = true) {
    h.receive(id, PeerLink{other, link(), on}, kChannelSession);
  }
};

std::size_t samples_from(const Harness& h, ConnectionId to, std::uint8_t from) {
  std::size_t n = 0;
  for (const PlayerSample& s : messages_to<PlayerSample>(h, to)) n += s.player_number == from ? 1 : 0;
  return n;
}
}  // namespace

TEST_CASE("steam guest links: two Steam guests in one place are offered each other's member id, nobody else") {
  for (const bool relay : {false, true}) {
    CAPTURE(relay);
    SteamRoom r(relay);
    const auto to_a = messages_to<PeerOffer>(r.h, 2);
    const auto to_b = messages_to<PeerOffer>(r.h, 3);
    REQUIRE(to_a.size() == 1);
    REQUIRE(to_b.size() == 1);
    CHECK(to_a[0].other == 3);
    CHECK(to_a[0].member == kMemberB);
    CHECK(to_b[0].other == 2);
    CHECK(to_b[0].member == kMemberA);
    CHECK(to_a[0].link == to_b[0].link);
    CHECK(to_a[0].pair_key == to_b[0].pair_key);
    CHECK(to_a[0].pair_key != std::array<std::uint8_t, 32>{});
    CHECK(to_a[0].near_distance == SessionConfig{}.near_distance);
    CHECK(to_a[0].far_pose_every == SessionConfig{}.far_pose_every);
    // The host's game and the non-Steam guest (direct, or relay room at 127.0.0.1) get no offer, and no message
    // the server sent anyone names a non-Steam player's member, address or port.
    CHECK(messages_to<PeerOffer>(r.h, 1).empty());
    CHECK(messages_to<PeerOffer>(r.h, 4).empty());
    CHECK(r.h.session.stats().peer_offers == 1);
    for (const Sent& s : r.h.sent) {
      Bytes b = bytes_of(s.message);
      const Bytes direct{25, 1, 2, 3};
      CHECK(std::search(b.begin(), b.end(), direct.begin(), direct.end()) == b.end());
    }
    // No log line holds an address, a port or a member id.
    for (const std::string& line : r.logs) {
      CAPTURE(line);
      for (const char* bad : {"127.0.0.1", "25.1.2.3", "52001", "52002", "52003", "40404", "41000"}) {
        CHECK(line.find(bad) == std::string::npos);
      }
      CHECK(line.find(std::to_string(kMemberA)) == std::string::npos);
      CHECK(line.find(std::to_string(kMemberB)) == std::string::npos);
    }
  }
}

TEST_CASE("steam guest links: no offer without the Steam map, in two places, or with steam_links off") {
  SteamRoom r(false);
  r.h.clear();
  // Bob goes elsewhere: the offer is withdrawn from both.
  r.h.receive(3, sample_at("Village", 0.0f), kChannelPlayerSamples);
  r.h.run(250'000);
  CHECK(messages_to<PeerEnd>(r.h, 2).size() == 1);
  CHECK(messages_to<PeerEnd>(r.h, 3).size() == 1);
  CHECK(messages_to<PeerEnd>(r.h, 1).empty());
  CHECK(messages_to<PeerEnd>(r.h, 4).empty());
  CHECK(r.h.session.stats().peer_ends == 1);
  r.h.clear();
  // Back in one place: a new offer, a new link number.
  r.h.receive(3, sample_at("Field", 0.0f), kChannelPlayerSamples);
  r.h.run(250'000);
  CHECK(messages_to<PeerOffer>(r.h, 2).size() == 1);
  // The helper forgets Bob (PEER out): withdrawn.
  r.h.clear();
  r.h.session.set_steam_member(52002, 0);
  r.h.run(250'000);
  CHECK(messages_to<PeerEnd>(r.h, 2).size() == 1);

  SessionConfig off;
  off.steam_links = false;
  Harness h(off);
  const std::uint32_t loopback = enet_address(127, 0, 0, 1);
  h.join(2, "Ann", loopback, 52001);
  h.join(3, "Bob", loopback, 52002);
  h.session.set_steam_member(52001, kMemberA);
  h.session.set_steam_member(52002, kMemberB);
  h.receive(2, sample_at("Field", 0.0f), kChannelPlayerSamples);
  h.receive(3, sample_at("Field", 0.0f), kChannelPlayerSamples);
  h.run(500'000);
  CHECK(messages_to<PeerOffer>(h, 2).empty());
}

TEST_CASE("steam guest links: up from both stops relaying the pair's three streams to each other, only them") {
  SteamRoom r(false);
  r.up(2, 3);
  r.h.clear();
  r.h.receive(2, sample_at("Field", 1.0f), kChannelPlayerSamples);
  CHECK(samples_from(r.h, 3, 2) == 1);   // one side up: still relayed
  r.up(3, 2);
  r.h.clear();
  const std::uint8_t pose_channel = channel_of(Message{a_pose()});
  for (int i = 0; i < 3; ++i) {
    r.h.now += 33'000;
    r.h.receive(2, sample_at("Field", 2.0f), kChannelPlayerSamples);
    r.h.receive(2, a_pose(), pose_channel);
    r.h.receive(2, NaviSample{}, kChannelPlayerSamples);
    r.h.receive(3, sample_at("Field", 2.0f), kChannelPlayerSamples);
  }
  CHECK(samples_from(r.h, 3, 2) == 0);
  CHECK(messages_to<PlayerPose>(r.h, 3).empty());
  CHECK(messages_to<NaviSample>(r.h, 3).empty());
  CHECK(samples_from(r.h, 2, 3) == 0);
  CHECK(samples_from(r.h, 1, 2) == 3);   // the host's game and the other guest still get them by the server
  CHECK(samples_from(r.h, 4, 2) == 3);
  CHECK(messages_to<PlayerPose>(r.h, 1).size() == 3);
  CHECK(messages_to<NaviSample>(r.h, 4).size() == 3);
  CHECK(r.h.session.stats().peer_link_skipped == 3 * 4);
  // Down (1 s quiet on Ann's side): relayed again at once.
  r.up(2, 3, false);
  r.h.clear();
  r.h.receive(2, sample_at("Field", 3.0f), kChannelPlayerSamples);
  CHECK(samples_from(r.h, 3, 2) == 1);
  // A PEER_LINK naming a link that is not the sender's is dropped.
  const auto skipped = r.h.session.stats().peer_link_dropped;
  r.h.receive(4, PeerLink{2, r.link(), true}, kChannelSession);
  CHECK(r.h.session.stats().peer_link_dropped == skipped + 1);
  // Bob leaves: Ann is told, and gets everything by the server again.
  r.up(2, 3);
  r.up(3, 2);
  r.h.clear();
  r.h.session.disconnected(3, r.h.now);
  r.h.collect();
  CHECK(messages_to<PeerEnd>(r.h, 2).size() == 1);
}

TEST_CASE("steam guest links (review-0144-by): the host's Steam helper gone forgets every port, links end") {
  SteamRoom r(false);
  r.up(2, 3);
  r.up(3, 2);
  r.h.clear();
  r.h.session.set_steam_member(0, 0);   // (coop_host_menu: the helper ended while the server goes on)
  r.h.run(250'000);
  CHECK(messages_to<PeerEnd>(r.h, 2).size() == 1);
  CHECK(messages_to<PeerEnd>(r.h, 3).size() == 1);
  // A later 127.0.0.1 guest on a port the old helper had (a relay room's) is never taken for a Steam guest.
  const std::uint32_t loopback = enet_address(127, 0, 0, 1);
  r.h.session.disconnected(3, r.h.now);
  r.h.collect();
  r.h.join(5, "Rel", loopback, 52002);
  r.h.receive(5, sample_at("Field", 0.0f), kChannelPlayerSamples);
  r.h.run(250'000);
  CHECK(messages_to<PeerOffer>(r.h, 2).empty());
  CHECK(messages_to<PeerOffer>(r.h, 5).empty());
  CHECK(r.h.session.stats().peer_offers == 1);
}

TEST_CASE("steam guest links: a game that saw the link later puts it down, no new offer until the place changes") {
  SteamRoom r(false);
  r.up(2, 3);
  r.up(3, 2);
  r.h.clear();
  PeerLink worse{3, r.link(), false};
  worse.worse = true;
  r.h.receive(2, worse, kChannelSession);
  CHECK(messages_to<PeerEnd>(r.h, 2).size() == 1);
  CHECK(messages_to<PeerEnd>(r.h, 3).size() == 1);
  CHECK(r.h.session.stats().peer_ends == 1);
  CHECK(std::any_of(r.logs.begin(), r.logs.end(), [](const std::string& l) {
    return l.find("put down by player 2 (later than the server path)") != std::string::npos;
  }));
  // Relayed again, and no new offer in this place; a late up from either changes nothing.
  r.h.clear();
  r.up(3, 2);
  r.h.receive(2, sample_at("Field", 1.0f), kChannelPlayerSamples);
  r.h.run(500'000);
  CHECK(samples_from(r.h, 3, 2) >= 1);
  CHECK(messages_to<PeerOffer>(r.h, 2).empty());
  CHECK(messages_to<PeerEnd>(r.h, 2).empty());
  // Another place and back: offered again (a new link), no second PEER_END for the old one.
  r.h.receive(3, sample_at("Village", 0.0f), kChannelPlayerSamples);
  r.h.run(250'000);
  CHECK(messages_to<PeerEnd>(r.h, 2).empty());
  r.h.receive(3, sample_at("Field", 0.0f), kChannelPlayerSamples);
  r.h.run(250'000);
  const auto again = messages_to<PeerOffer>(r.h, 2);
  REQUIRE(again.size() == 1);
  CHECK(again[0].link != r.link());
}

TEST_CASE("steam guest links: poses by the server from one side: that side's poses relayed, samples stay linked") {
  SteamRoom r(false);
  PeerLink ann{3, r.link(), true};
  ann.poses_by_server = true;
  r.h.receive(2, ann, kChannelSession);
  r.up(3, 2);
  r.h.clear();
  const std::uint8_t pose_channel = channel_of(Message{a_pose()});
  for (int i = 0; i < 3; ++i) {
    r.h.now += 33'000;
    r.h.receive(2, sample_at("Field", 2.0f), kChannelPlayerSamples);
    r.h.receive(2, a_pose(), pose_channel);
    r.h.receive(3, a_pose(), pose_channel);
  }
  CHECK(samples_from(r.h, 3, 2) == 0);                  // Ann's samples: by the link
  CHECK(messages_to<PlayerPose>(r.h, 3).size() == 3);   // Ann's poses: by the server again
  CHECK(messages_to<PlayerPose>(r.h, 2).empty());       // Bob's poses: still by the link
}

// ---- fix-spawn-grief-0144: a player's made OBJECT_SPAWN is checked (coop/protocol/spawn_guard.hpp) ----

namespace {
struct GuardHarness : Harness {
  std::vector<std::string> lines;
  // reliable: the session's own budget of reliable messages a second (SessionConfig), 0 its default.
  explicit GuardHarness(std::uint32_t reliable = 0) : Harness(guard_config(lines, reliable)) {
    join(1, "Link");
    join(2, "Zelda");
    join(3, "Grief");
    receive(1, present_in("Graveyard", {}), kChannelOwnership);
    receive(2, present_in("Graveyard", {}), kChannelOwnership);
    receive(3, present_in("Graveyard", {}), kChannelOwnership);
    clear();
  }
  static SessionConfig guard_config(std::vector<std::string>& lines, std::uint32_t reliable) {
    SessionConfig config;
    if (reliable != 0) config.reliable_per_second = reliable;
    config.log = [&lines](const std::string& line) { lines.push_back(line); };
    return config;
  }
  std::size_t said(const std::string& part) const {
    return static_cast<std::size_t>(std::count_if(lines.begin(), lines.end(), [&](const std::string& l) {
      return l.starts_with("spawn guard: ") && l.find(part) != std::string::npos;
    }));
  }
};
}  // namespace

TEST_CASE("fix-spawn-grief-0144: a boss, an NPC or any other actor made by a player is refused, never relayed") {
  GuardHarness h;
  std::uint64_t n = 0;
  for (const char* actor : {"Enemy_DungeonBoss_Ganon", "Enemy_MiddleBoss_Poe_Meg", "Npc_Malon", "Obj_Chest",
                            "Enemy_Stalchild_Dictionary", "Enemy_KotakeKoumeBattleManager"}) {
    h.receive(3, ObjectSpawn{0, ObjectId{ObjectKind::made, 3, ++n}, actor, 0, state_at(1, 1)}, kChannelOwnership);
  }
  CHECK(h.sent.empty());
  CHECK(h.session.object_count() == 0);
  CHECK(h.session.stats().spawn_refused_actor == n);
  // One line a minute per player, naming the player and the actor.
  CHECK(h.said("refused player 3 (Grief) in Graveyard: Enemy_DungeonBoss_Ganon: actor not allowed") == 1);
  CHECK(h.said("") == 1);
  h.now += 61'000'000;
  h.receive(3, ObjectSpawn{0, ObjectId{ObjectKind::made, 3, ++n}, "Npc_Malon", 0, state_at(1, 1)}, kChannelOwnership);
  CHECK(h.said("in Graveyard: Npc_Malon: actor not allowed") == 1);
  CHECK(h.said("6 refused since the last line, 7 since it joined") == 1);
  CHECK(h.session.guard_refusals(3) == 7);
  CHECK(h.session.guard_refusals(1) == 0);
}

TEST_CASE("fix-spawn-grief-0144: legit made spawns pass (a shot, a bomb, a rolled enemy, a minion, a slot child)") {
  GuardHarness h;
  const auto made = [](std::uint64_t v) { return ObjectId{ObjectKind::made, 1, v}; };
  h.receive(1, ObjectSpawn{0, made(1), "Item_Bomb", object_spawn::projectile, state_at(1, 1)}, kChannelOwnership);
  h.receive(1, ObjectSpawn{0, made(2), "NormalArrow", object_spawn::projectile, state_at(1, 1)}, kChannelOwnership);
  h.receive(1, ObjectSpawn{0, made(3), "Octorok_Bullet", object_spawn::projectile, state_at(1, 1)},
            kChannelOwnership);
  h.receive(1, ObjectSpawn{0, made(4), "Enemy_Stalchild", 0, state_at(1, 1)}, kChannelOwnership);
  h.receive(1, ObjectSpawn{0, made(5), "Enemy_DungeonBoss_Gohma_Egg", 0, state_at(1, 1)}, kChannelOwnership);
  ObjectState slot = state_at(1, 1);
  slot.slot = ObjectSlot{};
  h.receive(1, ObjectSpawn{0, made(6), "Weapon_PoeCantera", 0, slot}, kChannelOwnership);
  CHECK(h.session.object_count() == 6);
  CHECK(messages_to<ObjectSpawn>(h, 2).size() == 6);
  CHECK(h.session.stats().spawn_refused_actor + h.session.stats().spawn_refused_many +
            h.session.stats().spawn_refused_fast ==
        0);
  // A slot child's name without its slot is no made spawn (a boss part, an object).
  h.receive(1, ObjectSpawn{0, made(7), "Weapon_PoeCantera", 0, state_at(1, 1)}, kChannelOwnership);
  h.receive(1, ObjectSpawn{0, made(8), "Enemy_DungeonBoss_Morpha_Tentacle", 0, state_at(1, 1)}, kChannelOwnership);
  CHECK(h.session.stats().spawn_refused_actor == 2);
}

TEST_CASE("fix-dmt-rocks-spawn-guard-0152: the trail's rocks reach the others, only from a player on the trail") {
  GuardHarness h;
  const auto made = [](std::uint64_t v) { return ObjectId{ObjectKind::made, 1, v}; };
  h.receive(1, ObjectSpawn{0, made(1), "Obj_RollingRock_A_02", 0, state_at(1, 1)}, kChannelOwnership);  // Graveyard
  CHECK(h.session.object_count() == 0);
  CHECK(h.session.stats().spawn_refused_actor == 1);
  h.receive(1, present_in("DeathMountainTrail_Adult", {}), kChannelOwnership);
  h.receive(2, present_in("DeathMountainTrail_Adult", {}), kChannelOwnership);
  h.clear();
  h.receive(1, ObjectSpawn{0, made(2), "Obj_RollingRock_A_02", 0, state_at(1, 1)}, kChannelOwnership);
  h.receive(1, ObjectSpawn{0, made(3), "Obj_RollingRock_A_03", 0, state_at(1, 1)}, kChannelOwnership);
  CHECK(messages_to<ObjectSpawn>(h, 2).size() == 2);
  CHECK(messages_to<ObjectSpawn>(h, 3).empty());  // not on the trail
  h.receive(1, ObjectSpawn{0, made(4), "Obj_RollingRock_A_01", 0, state_at(1, 1)}, kChannelOwnership);  // a placed one
  CHECK(h.session.object_count() == 2);
  CHECK(h.session.stats().spawn_refused_actor == 2);
  // The rock owner's next listing (never a rock in it) keeps them; its leaving the trail removes them for the others.
  h.receive(1, present_in("DeathMountainTrail_Adult", {}), kChannelOwnership);
  CHECK(h.session.object_count() == 2);
  h.receive(1, present_in("Graveyard", {}), kChannelOwnership);
  CHECK(h.session.object_count() == 0);
  CHECK(messages_to<ObjectRemove>(h, 2).size() == 2);
}

TEST_CASE("design-rogue-bosses B0: a Trial boss is made only while the host's run is on, two alive at most") {
  GuardHarness h;
  const auto made = [](std::uint64_t v) { return ObjectId{ObjectKind::made, 3, v}; };
  h.receive(3, ObjectSpawn{0, made(1), "Enemy_MiddleBoss_FlareDancer", 0, state_at(1, 1)}, kChannelOwnership);
  CHECK(h.session.object_count() == 0);
  CHECK(h.session.stats().spawn_refused_actor == 1);
  h.receive(1, ModData{0, "coop", "trial_run", {1, 2, 3}}, kChannelSession);  // the host's run is on
  h.receive(3, ObjectSpawn{0, made(2), "Enemy_MiddleBoss_FlareDancer", 0, state_at(1, 1)}, kChannelOwnership);
  h.receive(3, ObjectSpawn{0, made(3), "Enemy_MiddleBoss_Lizalfos", 0, state_at(1, 1)}, kChannelOwnership);
  h.receive(3, ObjectSpawn{0, made(4), "Enemy_MiddleBoss_Lizalfos", 0, state_at(1, 1)}, kChannelOwnership);
  CHECK(h.session.object_count() == 2);
  CHECK(h.session.stats().spawn_refused_many == 1);
  // Never a boss outside the list, run on or not.
  h.receive(3, ObjectSpawn{0, made(5), "Enemy_DungeonBoss_Ganon", 0, state_at(1, 1)}, kChannelOwnership);
  CHECK(h.session.stats().spawn_refused_actor == 2);
}

TEST_CASE("design-trial-six-merge-0153: a Trial run's chest and pot reach the others only while the host's run is on") {
  GuardHarness h;
  const auto made = [](std::uint64_t v) { return ObjectId{ObjectKind::made, 1, (std::uint64_t{2} << 42) | v}; };
  h.receive(1, ObjectSpawn{0, made(1), "Obj_Pot_A_01", 0, state_at(1, 1)}, kChannelOwnership);
  CHECK(h.session.object_count() == 0);
  CHECK(h.session.stats().spawn_refused_actor == 1);
  h.receive(1, ModData{0, "coop", "trial_run", {1, 2, 3}}, kChannelSession);  // the host's run is on
  h.receive(1, ObjectSpawn{0, made(2), "Obj_Pot_A_01", 0, state_at(1, 1)}, kChannelOwnership);
  h.receive(1, ObjectSpawn{0, made(3), "Obj_TBox_A_01", 0, state_at(1, 1)}, kChannelOwnership);
  CHECK(h.session.object_count() == 2);
  REQUIRE(messages_to<ObjectSpawn>(h, 2).size() == 2);
  CHECK(messages_to<ObjectSpawn>(h, 2)[0].id == made(2));  // the kind's bits come through
  h.receive(1, ObjectSpawn{0, made(4), "Obj_TBox_A_06", 0, state_at(1, 1)}, kChannelOwnership);  // no prop of a run
  CHECK(h.session.stats().spawn_refused_actor == 2);
}

namespace {
// The host (player 1) and two guests in the arena, the host's run on, a chest and a pot of theirs in every game.
struct TrialPropHarness : Harness {
  static ObjectId prop(std::uint64_t kind, std::uint64_t v) { return {ObjectKind::made, 1, (kind << 42) | v}; }
  const ObjectId chest = prop(1, 1);
  const ObjectId pot = prop(2, 2);
  const std::string arena = "BarinadeStage";
  TrialPropHarness() : Harness(quiet_config()) {
    join(1, "Link");
    join(2, "Zelda");
    join(3, "Ruto");
    for (ConnectionId id : {1u, 2u, 3u}) receive(id, present_in(arena, {}), kChannelOwnership);
    receive(1, ModData{0, "coop", "trial_run", {1, 2, 3}}, kChannelSession);
    receive(1, ObjectSpawn{0, chest, "Obj_TBox_A_02", 0, state_at(1, 1)}, kChannelOwnership);
    receive(1, ObjectSpawn{0, pot, "Obj_Pot_A_01", 0, state_at(3, 1)}, kChannelOwnership);
    for (ConnectionId id : {1u, 2u, 3u}) list(id);
    clear();
  }
  void list(ConnectionId id) { receive(id, present_in(arena, {chest, pot}), kChannelOwnership); }
  // Player 2 beside them and the host far off: the server hands them to player 2.
  void hand_to_guest() {
    stand_at(1, 60);
    stand_at(2, 3);
    run(8 * kSecond);
    REQUIRE(session.object_owner(chest) == owned(2, 1));
    REQUIRE(session.object_owner(pot) == owned(2, 1));
    clear();
  }
  void stand_at(ConnectionId id, float x) { receive(id, standing(arena, x), kChannelPlayerSamples); }
};
}  // namespace

TEST_CASE("fix-trial-props-host-reload-0152: the host's arena loads again: their chest and pots go in every game") {
  TrialPropHarness h;
  SUBCASE("still the host's") {}
  SUBCASE("the guest's since before") { h.hand_to_guest(); }
  h.receive(1, PlayerStatus{0, status::loading}, kChannelSession);
  h.run(4 * kSecond);  // (the server hands them to a player who can play)
  CHECK(h.session.object_owner(h.chest)->first != 1);
  CHECK(h.session.object_count() == 2);
  h.receive(1, PlayerStatus{0, 0}, kChannelSession);
  h.clear();
  h.receive(1, present_in(h.arena, {}), kChannelOwnership);
  CHECK(h.session.object_count() == 0);
  CHECK(messages_to<ObjectRemove>(h, 2).size() == 2);
  CHECK(messages_to<ObjectRemove>(h, 3).size() == 2);
  CHECK(messages_to<ObjectSpawn>(h, 1).empty());  // (the old ones are not sent back to the host)
  // What the run makes anew stands alone.
  const ObjectId again = TrialPropHarness::prop(1, 9);
  h.receive(1, ObjectSpawn{0, again, "Obj_TBox_A_02", 0, state_at(1, 1)}, kChannelOwnership);
  h.receive(1, present_in(h.arena, {again}), kChannelOwnership);
  h.run(2 * kSecond);
  CHECK(h.session.object_count() == 1);
}

TEST_CASE("fix-trial-props-host-reload-0152: the host's own delete reaches every copy, whoever owns it now") {
  // (a time-out, a wave change, the run's end, /trial props clear: all are the host's game deleting its actor. Owned by
  // the guest, no word is sent for it: it just leaves the host's list.)
  TrialPropHarness h;
  h.hand_to_guest();
  SUBCASE("both") {
    h.receive(1, present_in(h.arena, {}), kChannelOwnership);
    CHECK(h.session.object_count() == 0);
    CHECK(messages_to<ObjectRemove>(h, 2).size() == 2);
    CHECK(messages_to<ObjectRemove>(h, 3).size() == 2);
  }
  SUBCASE("the chest alone: the pot stays the guest's") {
    h.receive(1, present_in(h.arena, {h.pot}), kChannelOwnership);
    REQUIRE(messages_to<ObjectRemove>(h, 2).size() == 1);
    CHECK(messages_to<ObjectRemove>(h, 2)[0].id == h.chest);
    CHECK(h.session.object_owner(h.pot) == owned(2, 1));
  }
  SUBCASE("the run is over first") {
    h.receive(1, ModData{0, "coop", "trial_run", {}}, kChannelSession);
    h.receive(1, present_in(h.arena, {}), kChannelOwnership);
    CHECK(h.session.object_count() == 0);
    CHECK(messages_to<ObjectRemove>(h, 3).size() == 2);
  }
  SUBCASE("the host walks out of the arena") {
    h.receive(1, present_in("Field", {}), kChannelOwnership);
    CHECK(h.session.object_count() == 0);
    CHECK(messages_to<ObjectRemove>(h, 2).size() == 2);
  }
}

TEST_CASE("fix-trial-pot-host-keeps-broken-0152: the guest's word on a pot it broke reaches its maker, with the breaker") {
  TrialPropHarness h;
  h.hand_to_guest();
  bool own_hit = false;
  SUBCASE("a guess") {}
  SUBCASE("his own hit") { own_hit = true; }
  h.receive(2, ObjectRemove{0, h.pot, 1, RemoveReason::dead, {3, 0, 0}, 3, own_hit}, kChannelOwnership);
  REQUIRE(messages_to<ObjectRemove>(h, 1).size() == 1);
  CHECK(messages_to<ObjectRemove>(h, 1)[0].own_hit == own_hit);
  CHECK(messages_to<ObjectRemove>(h, 1)[0].player_number == 2);
  CHECK(messages_to<ObjectRemove>(h, 1)[0].breaker == 3);
  CHECK(messages_to<ObjectRemove>(h, 3).size() == 1);
  CHECK(h.session.object_count() == 1);
}

TEST_CASE("fix-trial-props-host-reload-0152: a guest's load takes no prop from the others") {
  TrialPropHarness h;
  SUBCASE("the host's") {}
  SUBCASE("the guest's: back to the host") { h.hand_to_guest(); }
  h.receive(2, PlayerStatus{0, status::loading}, kChannelSession);
  h.run(kSecond);
  h.receive(2, PlayerStatus{0, 0}, kChannelSession);
  h.receive(2, present_in(h.arena, {}), kChannelOwnership);
  CHECK(messages_to<ObjectSpawn>(h, 2).size() == 2);  // sent to them again
  h.run(2 * kSecond);
  CHECK(h.session.object_count() == 2);
  CHECK(messages_to<ObjectRemove>(h, 3).empty());
  CHECK(h.session.object_owner(h.chest)->first == 1);
}

TEST_CASE("fix-trial-props-host-reload-0152: a host who leaves hands the props on, and the new host's load ends them") {
  TrialPropHarness h;
  h.stand_at(2, 60);
  h.stand_at(3, 3);
  h.session.disconnected(1, h.now);
  h.collect();
  CHECK(h.session.object_count() == 2);
  h.receive(2, ModData{0, "coop", "trial_run", {1, 2, 3}}, kChannelSession);  // the new host goes on with the run
  h.run(6 * kSecond);
  CHECK(h.session.object_count() == 2);
  h.receive(2, PlayerStatus{0, status::loading}, kChannelSession);
  h.run(kSecond);
  h.receive(2, PlayerStatus{0, 0}, kChannelSession);
  h.clear();
  h.receive(2, present_in(h.arena, {}), kChannelOwnership);
  CHECK(h.session.object_count() == 0);
  CHECK(messages_to<ObjectRemove>(h, 3).size() == 2);
  CHECK(messages_to<ObjectSpawn>(h, 2).empty());  // not made here a second time
}

TEST_CASE("fix-spawn-grief-0144: a flood of made enemies is capped by rate and by live count") {
  GuardHarness h;
  std::uint64_t n = 0;
  // Made and removed at once, again and again: a burst of 32, then one each 125 ms.
  for (int i = 0; i < 36; ++i) {
    const ObjectId id{ObjectKind::made, 3, ++n};
    h.receive(3, ObjectSpawn{0, id, "Enemy_IronKnuckle_White", 0, state_at(1, 1)}, kChannelOwnership);
    h.receive(3, ObjectRemove{0, id, 0, RemoveReason::gone, {}}, kChannelOwnership);
  }
  CHECK(h.session.object_count() == 0);
  CHECK(h.session.stats().spawn_refused_fast == 4);
  CHECK(h.said("in Graveyard: Enemy_IronKnuckle_White: too fast") == 1);
  // Spread out over time: at most 32 alive.
  const std::uint64_t first_alive = n + 1;
  for (int i = 0; i < 44; ++i) {
    h.now += 1'000'000;
    h.receive(3, ObjectSpawn{0, ObjectId{ObjectKind::made, 3, ++n}, "Enemy_IronKnuckle_White", 0, state_at(1, 1)},
              kChannelOwnership);
  }
  CHECK(h.session.object_count() == 32);
  CHECK(h.session.stats().spawn_refused_many == 12);
  // One removed: one more may come.
  h.receive(3, ObjectRemove{0, ObjectId{ObjectKind::made, 3, first_alive}, 0, RemoveReason::dead, {}}, kChannelOwnership);
  h.now += 1'000'000;
  h.receive(3, ObjectSpawn{0, ObjectId{ObjectKind::made, 3, ++n}, "Enemy_IronKnuckle_White", 0, state_at(1, 1)},
            kChannelOwnership);
  CHECK(h.session.stats().spawn_refused_many == 12);
  // Another player's own budget is untouched.
  h.receive(2, ObjectSpawn{0, ObjectId{ObjectKind::made, 2, 1}, "Enemy_Stalchild", 0, state_at(1, 1)},
            kChannelOwnership);
  CHECK(messages_to<ObjectSpawn>(h, 1).back().id == ObjectId{ObjectKind::made, 2, 1});
}

TEST_CASE("fix-spawn-grief-0144: the host's Trial run raises the enemy caps, a guest's own trial_run does not") {
  GuardHarness h;
  h.receive(3, ModData{0, "coop", "trial_run", {1, 2, 3}}, kChannelSession);  // a guest's: not the host's
  std::uint64_t n = 0;
  for (int i = 0; i < 36; ++i) {
    h.now += 125'000;  // (never faster than the rate: only the live count refuses)
    h.receive(3, ObjectSpawn{0, ObjectId{ObjectKind::made, 3, ++n}, "Enemy_Moblin", 0, state_at(1, 1)},
              kChannelOwnership);
  }
  CHECK(h.session.object_count() == 32);
  CHECK(h.session.stats().spawn_refused_many == 4);
  h.receive(1, ModData{0, "coop", "trial_run", {1, 2, 3}}, kChannelSession);  // the host's run is on
  h.now += 10'000'000;
  for (int i = 0; i < 32; ++i) {
    h.receive(3, ObjectSpawn{0, ObjectId{ObjectKind::made, 3, ++n}, "Enemy_Moblin", 0, state_at(1, 1)},
              kChannelOwnership);
  }
  CHECK(h.session.stats().spawn_refused_fast == 0);
  CHECK(h.session.stats().spawn_refused_many == 4);
  CHECK(h.session.object_count() == 64);
}

TEST_CASE("fix-stalchild-spawn-rate-0152: a running Link's night Stalchildren all reach the others") {
  // Player logs: HyruleField_Adult at night, 'Enemy_Stalchild: too fast (live 0)', 59 refused in one session. The field's
  // spawner makes them around the running Link and takes them away about a second later: 9 a second for 10 s.
  GuardHarness h;
  h.receive(1, present_in("HyruleField_Adult", {}), kChannelOwnership);
  h.receive(2, present_in("HyruleField_Adult", {}), kChannelOwnership);
  h.clear();
  const auto made = [](std::uint64_t v) { return ObjectId{ObjectKind::made, 1, v}; };
  for (std::uint64_t n = 1; n <= 90; ++n) {
    h.receive(1, ObjectSpawn{0, made(n), "Enemy_Stalchild", 0, state_at(1, 1)}, kChannelOwnership);
    if (n > 10) h.receive(1, ObjectRemove{0, made(n - 10), 0, RemoveReason::gone, {}}, kChannelOwnership);
    h.now += 111'000;
  }
  CHECK(messages_to<ObjectSpawn>(h, 2).size() == 90);
  CHECK(messages_to<ObjectRemove>(h, 2).size() == 80);
  CHECK(h.session.stats().spawn_refused_fast == 0);
  CHECK(h.session.object_count() == 10);
}

TEST_CASE("fix-rando-owed-token-item-0152: a Gold Skulltula's seed item is named through the server, by placed source only") {
  ObjectHarness h;
  h.receive(1, sample_in("Graveyard"), kChannelPlayerSamples);
  h.receive(2, sample_in("Graveyard"), kChannelPlayerSamples);
  h.receive(3, sample_in("Graveyard"), kChannelPlayerSamples);
  h.clear();
  const ObjectId skulltula{ObjectKind::placed, 0, 0x7d0c91bb1c9a4ce5};
  DropSpawn d{0, ObjectId{ObjectKind::made, 3, 5}, "Graveyard", "Obj_Bomb_GS", {1.0f, 0.0f, 0.0f}, 5,
              drop_spawn::sourced, skulltula};
  h.receive(3, d, kChannelOwnership);
  h.receive(3, d, kChannelOwnership);  // told again for a player who came in
  CHECK(messages_to<DropSpawn>(h, 1).size() == 2);
  d.id.maker = 2;
  h.receive(2, d, kChannelOwnership);  // another game that has it too: no roll, nothing withheld
  CHECK(messages_to<DropSpawn>(h, 1).size() == 3);
  CHECK(h.session.stats().drop_refused == 0);
  d.source = {ObjectKind::made, 2, 9};
  h.receive(2, d, kChannelOwnership);
  d.flags = 0, d.source = {};
  h.receive(2, d, kChannelOwnership);
  CHECK(messages_to<DropSpawn>(h, 1).size() == 3);
  CHECK(h.session.stats().drop_refused == 2);
}

TEST_CASE("fix-spawn-grief-0144: DROP_SPAWN only of a shared pickup, in the sender's scene, at a game's rate") {
  ObjectHarness h;
  h.receive(1, sample_in("Graveyard"), kChannelPlayerSamples);
  h.receive(2, sample_in("Graveyard"), kChannelPlayerSamples);
  h.receive(3, sample_in("Graveyard"), kChannelPlayerSamples);
  h.clear();
  std::uint64_t n = 0;
  const auto drop = [&](const char* scene, const char* actor) {
    return DropSpawn{0, ObjectId{ObjectKind::made, 3, ++n}, scene, actor, {1.0f, 0.0f, 0.0f}, 5, 0};
  };
  h.receive(3, drop("Graveyard", "Enemy_Moblin"), kChannelOwnership);
  h.receive(3, drop("Graveyard", "Obj_HeartContainer"), kChannelOwnership);
  h.receive(3, drop("Kakariko", "Obj_Rupee_Gold"), kChannelOwnership);
  CHECK(messages_to<DropSpawn>(h, 1).empty());
  CHECK(h.session.stats().drop_refused == 3);
  for (int i = 0; i < 40; ++i) h.receive(3, drop("Graveyard", "Obj_Rupee_Gold"), kChannelOwnership);
  CHECK(messages_to<DropSpawn>(h, 1).size() == 32);
  CHECK(h.session.stats().drop_refused == 11);
  h.now += 1'000'000;
  h.receive(3, drop("Graveyard", "Obj_Heart"), kChannelOwnership);
  CHECK(messages_to<DropSpawn>(h, 1).size() == 33);
  CHECK(h.session.guard_refusals(3) == 11);
}

TEST_CASE("fix-spawn-grief-0144: a flood of DUNGEON_EVENT / SWITCH_STATE / STORY_END is capped per player") {
  ObjectHarness h;
  h.receive(1, sample_in("Graveyard"), kChannelPlayerSamples);
  h.receive(3, sample_in("Graveyard"), kChannelPlayerSamples);
  h.clear();
  for (int i = 0; i < 50; ++i) h.receive(3, StoryEnd{0, 7, 0}, kChannelSession);
  CHECK(messages_to<StoryEnd>(h, 1).size() == 40);
  CHECK(h.session.stats().room_event_flood == 10);
  h.now += 1'000'000;
  h.receive(3, StoryEnd{0, 7, 0}, kChannelSession);
  CHECK(messages_to<StoryEnd>(h, 1).size() == 41);
  // STORY_RUNS is of the same count (0153): 19 of the second's 20 are left.
  for (int i = 0; i < 30; ++i) h.receive(3, StoryRuns{0, "Graveyard", "Dm_Kakariko_0040", {}, 0}, kChannelSession);
  CHECK(messages_to<StoryRuns>(h, 1).size() == 19);
}

TEST_CASE("fix-spawn-grief-0144: a boss death from a game not in that scene is relayed but never kept for joiners") {
  Harness h;
  h.join(1, "Link");
  h.join(2, "Grief");
  h.receive(2, sample_in("HyruleField"), kChannelPlayerSamples);
  h.clear();
  h.receive(2, BossScene{0, "InsideTheDekuTree", 0, BossSceneKind::outro_start, {}}, kChannelSession);
  CHECK(h.session.stats().boss_death_unkept == 1);
  h.clear();
  h.join(3, "Saria");
  CHECK(messages_to<BossScene>(h, 3).empty());
}

TEST_CASE("fix-spawn-grief-0144: world changes only in the sender's scene, near its Link, at a game's rate") {
  ObjectHarness h;
  PlayerSample at_home = sample_in("Kakariko");
  at_home.position = Vec3{0.0f, 0.0f, 0.0f};
  h.receive(1, at_home, kChannelPlayerSamples);
  h.receive(2, sample_in("Graveyard"), kChannelPlayerSamples);
  h.receive(3, at_home, kChannelPlayerSamples);
  h.clear();
  // Another player's scene: never relayed (the Graveyard has a player, but not the sender): held until the sender's
  // samples reach the Graveyard (fix-regress-hookshot-0144), which they never do here.
  h.receive(3, WorldBreak{0, "Graveyard", 0x99, {1.0f, 0.0f, 0.0f}, 0}, kChannelSession);
  CHECK(messages_to<WorldBreak>(h, 2).empty());
  CHECK(h.session.stats().world_held == 1);
  // Far from its Link: refused; near: relayed.
  h.receive(3, WorldBreak{0, "Kakariko", 0x98, {500.0f, 0.0f, 0.0f}, 0}, kChannelSession);
  CHECK(messages_to<WorldBreak>(h, 1).empty());
  h.receive(3, WorldBreak{0, "Kakariko", 0x97, {10.0f, 0.0f, 0.0f}, 0}, kChannelSession);
  CHECK(messages_to<WorldBreak>(h, 1).size() == 1);
  CHECK(h.session.stats().world_change_refused == 1);
  // 80 at once (a fast grass field: each tuft's break): all relayed (fix-autokick-honest-world-changes-0151: 160 at
  // once, then 40 a second; the rate itself is checked in that fix's test below).
  for (std::uint64_t i = 0; i < 80; ++i) {
    h.receive(3, WorldBreak{0, "Kakariko", 0x1000 + i, {10.0f, 0.0f, 0.0f}, 0}, kChannelSession);
  }
  CHECK(messages_to<WorldBreak>(h, 1).size() == 81);
  CHECK(h.session.stats().world_change_refused == 1);
  CHECK(h.session.guard_refusals(3) == 1);
  // Its samples go on in Kakariko and reach the Market: the Graveyard break it held is dropped, never relayed.
  h.receive(3, at_home, kChannelPlayerSamples);
  h.receive(3, sample_in("Market"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 2).empty());
  CHECK(h.session.stats().world_change_refused == 2);
}

TEST_CASE("fix-regress-hookshot-0144: world changes made just after a scene load are held until the first sample there") {
  ObjectHarness h;
  h.receive(1, sample_in("Graveyard"), kChannelPlayerSamples);
  PlayerSample at_home = sample_in("Kakariko");
  at_home.position = Vec3{0.0f, 0.0f, 0.0f};
  h.receive(2, at_home, kChannelPlayerSamples);
  h.clear();
  // Player 2's game has loaded the Graveyard; its reliable changes there come before its first (unreliable) sample.
  h.receive(2, WorldBreak{0, "Graveyard", 0x31, {900.0f, 0.0f, 0.0f}, 0}, kChannelSession);
  h.receive(2, cut_at("Graveyard", 900.0f), kChannelSession);
  CHECK(messages_to<WorldBreak>(h, 1).empty());
  CHECK(messages_to<GrassCut>(h, 1).empty());
  CHECK(h.session.stats().world_held == 2);
  h.receive(2, sample_in("Graveyard"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 1).size() == 1);
  CHECK(messages_to<GrassCut>(h, 1).size() == 1);
  CHECK(h.session.stats().world_change_refused == 0);
  CHECK(h.session.guard_refusals(2) == 0);
  // The break is kept for a player who comes later, as one sent after the sample would be.
  h.clear();
  h.receive(3, sample_in("Graveyard"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 3).size() == 1);
}

TEST_CASE("fix-regress-hookshot-0144: one player moving many objects at once is never refused, a flood still is") {
  ObjectHarness h;
  h.receive(1, sample_in("Graveyard"), kChannelPlayerSamples);
  h.receive(2, sample_in("Graveyard"), kChannelPlayerSamples);
  h.clear();
  // Ten objects moving for 3 s, each at its game's 20 a second (v0.15.0's first cap refused this after 120).
  for (int tick = 0; tick < 60; ++tick) {
    for (std::uint64_t o = 1; o <= 10; ++o) {
      h.receive(2, WorldMove{0, "Graveyard", 0x700 + o, h.now, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, 0},
                kChannelObjectSamples);
    }
    h.now += 50'000;
  }
  CHECK(messages_to<WorldMove>(h, 1).size() == 600);
  CHECK(h.session.guard_refusals(2) == 0);
  // One object flooded: refused past its burst.
  h.clear();
  for (int i = 0; i < 100; ++i) {
    h.receive(2, WorldMove{0, "Graveyard", 0x800, h.now, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, 0},
              kChannelObjectSamples);
  }
  CHECK(messages_to<WorldMove>(h, 1).size() == coop::protocol::spawn_guard::kWorldMoveBurst);
  CHECK(h.session.guard_refusals(2) == 100 - coop::protocol::spawn_guard::kWorldMoveBurst);
}

TEST_CASE("fix-regress-hookshot-0144: a joiner's world changes before its first sample are held, then relayed") {
  ObjectHarness h;
  h.receive(1, sample_in("Graveyard"), kChannelPlayerSamples);
  h.clear();
  h.receive(3, WorldBreak{0, "Graveyard", 0x41, {1.0f, 0.0f, 0.0f}, 0}, kChannelSession);
  h.receive(3, WorldMove{0, "Graveyard", 0x42, 1, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, 0}, kChannelObjectSamples);
  CHECK(messages_to<WorldBreak>(h, 1).empty());
  h.receive(3, present_in("Graveyard", {}), kChannelOwnership);
  // review-0144-cs: judged at its first sample there, once its Link's place is known, not at OBJECT_PRESENT.
  CHECK(messages_to<WorldBreak>(h, 1).empty());
  h.receive(3, sample_in("Graveyard"), kChannelPlayerSamples);
  CHECK(messages_to<WorldBreak>(h, 1).size() == 1);
  CHECK(messages_to<WorldMove>(h, 1).size() == 1);
  CHECK(h.session.stats().world_change_refused == 0);
}

TEST_CASE("fix-regress-hookshot-0144 (review-0144-cs): held world changes are judged against the Link place of the first sample") {
  ObjectHarness h;
  h.receive(1, sample_in("Graveyard"), kChannelPlayerSamples);
  h.receive(2, sample_in("Kakariko"), kChannelPlayerSamples);
  h.clear();
  h.receive(2, WorldBreak{0, "Graveyard", 0x51, {900.0f, 0.0f, 0.0f}, 0}, kChannelSession);
  h.receive(2, WorldBreak{0, "Graveyard", 0x52, {10.0f, 0.0f, 0.0f}, 0}, kChannelSession);
  CHECK(h.session.stats().world_held == 2);
  PlayerSample there = sample_in("Graveyard");
  there.position = Vec3{0.0f, 0.0f, 0.0f};
  h.receive(2, there, kChannelPlayerSamples);
  const auto relayed = messages_to<WorldBreak>(h, 1);
  REQUIRE(relayed.size() == 1);
  CHECK(relayed[0].hash == 0x52);
  CHECK(h.session.stats().world_change_refused == 1);
}

TEST_CASE("fix-regress-hookshot-0144: a public game's changes for a scene the sender is not in are never relayed nor kicked for") {
  Harness h(public_config());
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2));
  REQUIRE_FALSE(join_keyed(h, 3, "Saria", 3));
  h.receive(1, sample_in("Graveyard"), kChannelPlayerSamples);
  h.receive(2, sample_in("Graveyard"), kChannelPlayerSamples);
  h.receive(3, sample_in("Kakariko"), kChannelPlayerSamples);
  h.clear();
  for (std::uint64_t n = 0; n < 40; ++n) {
    h.receive(3, WorldBreak{0, "Graveyard", 0x500 + n, {1.0f, 0.0f, 0.0f}, 0}, kChannelSession);
  }
  h.run(6'000'000);
  h.receive(3, sample_in("Kakariko"), kChannelPlayerSamples);
  // Too old by now: the next one drops them (and is held itself).
  h.receive(3, WorldBreak{0, "Graveyard", 0x600, {1.0f, 0.0f, 0.0f}, 0}, kChannelSession);
  h.receive(3, sample_in("Market"), kChannelPlayerSamples);
  h.run(250'000);
  CHECK(messages_to<WorldBreak>(h, 1).empty());
  CHECK(messages_to<WorldBreak>(h, 2).empty());
  CHECK(h.session.stats().world_change_refused == 41);
  CHECK(h.session.player_count() == 3);
  CHECK(h.session.stats().auto_kicks == 0);
}

TEST_CASE("fix-spawn-grief-0144 (review-0144-bj): a placed announce never renames, and first announces are capped") {
  GuardHarness h;
  h.receive(3, present_in("Graveyard", {placed(1)}), kChannelOwnership);
  h.receive(3, ObjectSpawn{0, placed(1), "Enemy_Skulltula_Gold", 0, state_at(3, 1)}, kChannelOwnership);
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 1);
  // Renamed to a mini-boss: refused; the same name again (a room's keyed values, a hand-over): relayed.
  h.receive(3, ObjectSpawn{0, placed(1), "Enemy_MiddleBoss_BigOcto", 0, state_at(3, 1)}, kChannelOwnership);
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 1);
  CHECK(h.session.stats().placed_announce_refused == 1);
  h.receive(3, ObjectSpawn{0, placed(1), "Enemy_Skulltula_Gold", 0, state_at(3, 1)}, kChannelOwnership);
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 2);
  // fix-placed-announce-burst-0151: first announces are capped by what it lists in its scene (40 here, with the
  // Gold Skulltula 41: all taken), never one it does not list and own; what those names make in another game is
  // capped there (Sync::AnnouncedCopies).
  std::vector<ObjectId> fake{placed(1)};
  for (std::uint64_t i = 100; i < 140; ++i) fake.push_back(placed(i));
  h.receive(3, present_in("Graveyard", fake), kChannelOwnership);
  h.clear();
  for (std::size_t i = 1; i < fake.size(); ++i) {
    h.receive(3, ObjectSpawn{0, fake[i], "Enemy_Moblin", 0, state_at(3, 1)}, kChannelOwnership);
  }
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 40);
  CHECK(h.session.stats().placed_announce_refused == 1);
  h.receive(3, ObjectSpawn{0, placed(500), "Enemy_Moblin", 0, state_at(3, 1)}, kChannelOwnership);  // not listed
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 40);
  CHECK(h.session.guard_refusals(3) == 1);
}

TEST_CASE("fix-placed-announce-burst-0151: a scene load's 60 placed announces are all taken, again at the next load") {
  // Row 1912: Kokiri Forest (adult) names 55+ placed scrubs and enemies as it loads (IsLateEncounter, once each, never
  // again); the 25th on were refused 'too fast (live 24)' and stayed unnamed for the visit.
  GuardHarness h;
  std::vector<ObjectId> here;
  for (std::uint64_t i = 1; i <= 60; ++i) here.push_back(placed(i));
  h.receive(3, present_in("Graveyard", here), kChannelOwnership);
  h.clear();
  for (const ObjectId& oid : here) {
    h.receive(3, ObjectSpawn{0, oid, "Enemy_Scrub_Mad", 0, state_at(3, 1)}, kChannelOwnership);
  }
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 60);
  CHECK(messages_to<ObjectSpawn>(h, 2).size() == 60);
  CHECK(h.session.stats().placed_announce_refused == 0);
  // A rename is still refused.
  h.receive(3, ObjectSpawn{0, placed(7), "Enemy_MiddleBoss_BigOcto", 0, state_at(3, 1)}, kChannelOwnership);
  CHECK(h.session.stats().placed_announce_refused == 1);
  CHECK(h.said("placed announce Enemy_MiddleBoss_BigOcto: renames Enemy_Scrub_Mad") == 1);
  // The next scene at once (a door): its 60 are a whole burst again, then back, and they are replayed to a comer.
  std::vector<ObjectId> next;
  for (std::uint64_t i = 1001; i <= 1060; ++i) next.push_back(placed(i));
  h.receive(3, sample_in("Market"), kChannelPlayerSamples);
  h.receive(3, present_in("Market", next), kChannelOwnership);
  h.receive(1, sample_in("Market"), kChannelPlayerSamples);
  h.receive(1, present_in("Market", {}), kChannelOwnership);
  h.clear();
  for (const ObjectId& oid : next) {
    h.receive(3, ObjectSpawn{0, oid, "Enemy_Scrub_Deku_Brothers", 0, state_at(3, 1)}, kChannelOwnership);
  }
  CHECK(h.session.stats().placed_announce_refused == 1);
  CHECK(h.said("too fast") == 0);
  CHECK(h.said("too many alive") == 0);
}

TEST_CASE("fix-placed-announce-residual-0152: a dungeon's rooms walked through at once have all their placed announces taken") {
  // The Fire Temple: one scene, rooms of placed enemies that load and unload. The burst followed the room it was in
  // while the rooms before were still counted: 'too fast (live 12)'.
  GuardHarness h(5000);
  const auto room = [](std::uint64_t first, std::uint64_t count) {
    std::vector<ObjectId> ids;
    for (std::uint64_t i = 0; i < count; ++i) ids.push_back(placed(first + i));
    return ids;
  };
  const auto enter = [&h](const std::vector<ObjectId>& ids) {
    h.receive(3, present_in("Graveyard", ids), kChannelOwnership);
    for (const ObjectId& oid : ids) {
      h.receive(3, ObjectSpawn{0, oid, "Enemy_TorchSlug", 0, state_at(3, 1)}, kChannelOwnership);
    }
  };
  enter(room(1, 40));
  enter(room(101, 12));
  enter(room(201, 30));
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 82);
  // Back and forth through a door: nobody else had the room, so it was forgotten and is named again.
  h.clear();
  for (int n = 0; n < 5; ++n) {
    enter(room(1, 40));
    enter(room(101, 12));
  }
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 5 * 52);
  CHECK(h.session.stats().placed_announce_refused == 0);
  CHECK(h.said("too fast") == 0);
}

TEST_CASE("fix-placed-announce-residual-0152: made-up placements listed in turns end at the visit's bound") {
  GuardHarness h(5000);
  const std::size_t bound = coop::protocol::spawn_guard::kPlacedVisitMax;
  std::uint64_t next = 1;
  for (int n = 0; n < 15; ++n) {  // 1500 names, 100 listed at a time
    std::vector<ObjectId> ids;
    for (int i = 0; i < 100; ++i) ids.push_back(placed(next++));
    h.receive(3, present_in("Graveyard", ids), kChannelOwnership);
    for (const ObjectId& oid : ids) {
      h.receive(3, ObjectSpawn{0, oid, "Enemy_Moblin", 0, state_at(3, 1)}, kChannelOwnership);
    }
  }
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == bound);
  CHECK(h.session.stats().placed_announce_refused == 1500 - bound);
}

TEST_CASE("fix-placed-announce-burst-0151: a game-made enemy or enemy shot far from its Link is taken, a player shot not") {
  // Row 1912: 'Enemy_Guay_Boss: far from its Link' (Hyrule Field at night), 'Enemy_Stalchild', 'Octorok_Bullet' (an
  // Octorok's shot across Zora's Fountain, 26 in one line): made where its spawner or shooter is, refused once and
  // never sent again (unseen by the others).
  GuardHarness h;
  PlayerSample at = sample_in("Graveyard");
  at.position = Vec3{0.0f, 0.0f, 0.0f};
  h.receive(3, at, kChannelPlayerSamples);
  h.clear();
  std::uint64_t n = 0;
  for (const char* actor : {"Enemy_Guay_Boss", "Enemy_Stalchild", "Octorok_Bullet", "ScrubDeku_DekuNut"}) {
    CAPTURE(std::string(actor));
    h.receive(3, ObjectSpawn{0, ObjectId{ObjectKind::made, 3, ++n}, actor, 0, state_at(150.0f, 1)}, kChannelOwnership);
    CHECK(messages_to<ObjectSpawn>(h, 1).size() == n);
  }
  CHECK(h.session.stats().spawn_refused_far == 0);
  // A player's shot is made at its own Link: 150 m away it is still refused; a boss body anywhere (its kind).
  h.receive(3, ObjectSpawn{0, ObjectId{ObjectKind::made, 3, ++n}, "Item_Bomb", 0, state_at(150.0f, 1)},
            kChannelOwnership);
  CHECK(h.session.stats().spawn_refused_far == 1);
  h.receive(3, ObjectSpawn{0, ObjectId{ObjectKind::made, 3, ++n}, "Enemy_DungeonBoss_Ganon", 0, state_at(150.0f, 1)},
            kChannelOwnership);
  CHECK(h.session.stats().spawn_refused_actor == 1);
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 4);
}

TEST_CASE("fix-spawn-grief-0144 (review-0144-bj): a made spawn far from the sender's Link is refused") {
  GuardHarness h;
  PlayerSample here = sample_in("Graveyard");
  here.position = Vec3{0.0f, 0.0f, 0.0f};
  h.receive(3, here, kChannelPlayerSamples);
  h.clear();
  // (fix-placed-announce-burst-0151: a player's shot; a made enemy is not judged by its Link)
  ObjectState far = state_at(500.0f, 1);
  h.receive(3, ObjectSpawn{0, ObjectId{ObjectKind::made, 3, 1}, "Item_Bomb", 0, far}, kChannelOwnership);
  CHECK(h.session.stats().spawn_refused_far == 1);
  h.receive(3, ObjectSpawn{0, ObjectId{ObjectKind::made, 3, 2}, "Item_Bomb", 0, state_at(20.0f, 1)},
            kChannelOwnership);
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 1);
}

TEST_CASE("fix-farore-point-far-0152: a Farore's Wind point already there is taken far from its Link, a just set one not") {
  GuardHarness h;
  PlayerSample here = sample_in("Graveyard");
  here.position = Vec3{0.0f, 0.0f, 0.0f};
  h.receive(3, here, kChannelPlayerSamples);
  h.clear();
  std::uint64_t n = 0;
  const auto send = [&](const char* actor, std::uint8_t flags, float x) {
    h.receive(3, ObjectSpawn{0, ObjectId{ObjectKind::made, 3, ++n}, actor,
                             static_cast<std::uint8_t>(object_spawn::projectile | flags), state_at(x, 1)},
              kChannelOwnership);
  };
  // Come back in by the entrance (settled); out of a warp, the server's Link place still the one before (arrived).
  send("FaroreWindWarpPoint", object_spawn::settled, 300.0f);
  send("FaroreWindWarpPoint", object_spawn::arrived, 300.0f);
  CHECK(h.session.stats().spawn_refused_far == 0);
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 2);
  // Just set: at its own Link.
  send("FaroreWindWarpPoint", 0, 300.0f);
  CHECK(h.session.stats().spawn_refused_far == 1);
  // The flags free no other shot.
  send("Item_Bomb", object_spawn::settled, 300.0f);
  send("NormalArrow", object_spawn::arrived, 300.0f);
  CHECK(h.session.stats().spawn_refused_far == 3);
  // No finite place: not a message at all, with them too (and spawn_place_finite judges every kind).
  std::vector<std::uint8_t> bytes;
  CHECK(encode(Message{ObjectSpawn{0, ObjectId{ObjectKind::made, 3, ++n}, "FaroreWindWarpPoint", object_spawn::settled,
                                   state_at(std::numeric_limits<float>::infinity(), 1)}},
               bytes) != Error::none);
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 2);
}

TEST_CASE("fix-placed-announce-far-0144: a placed announce is taken far from its Link, renames and made spawns not") {
  // Rows 1819/1820: a large scene's placed enemies (Hyrule Field's ReDead, a Death Mountain Trail wall's Skullwalltula)
  // are made and announced by their owner well over kSpawnReachM from its Link; refused once, never sent again.
  GuardHarness h;
  PlayerSample here = sample_in("Graveyard");
  here.position = Vec3{0.0f, 0.0f, 0.0f};
  h.receive(3, here, kChannelPlayerSamples);
  h.clear();
  const ObjectState far = state_at(300.0f, 1);
  h.receive(3, present_in("Graveyard", {placed(5)}), kChannelOwnership);
  h.receive(3, ObjectSpawn{0, placed(5), "Enemy_ReDead_AlwaysRespawn", 0, far}, kChannelOwnership);
  CHECK(h.session.stats().placed_announce_refused == 0);
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 1);
  // The same name again from far (a hand-over, a room's keyed values): relayed.
  h.receive(3, ObjectSpawn{0, placed(5), "Enemy_ReDead_AlwaysRespawn", 0, state_at(400.0f, 1)}, kChannelOwnership);
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 2);
  // A rename (far or near) is still refused.
  h.receive(3, ObjectSpawn{0, placed(5), "Enemy_MiddleBoss_BigOcto", 0, far}, kChannelOwnership);
  CHECK(h.session.stats().placed_announce_refused == 1);
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 2);
  // A player's made shot 300 m away is still refused (fix-placed-announce-burst-0151: a made enemy is not).
  h.receive(3, ObjectSpawn{0, ObjectId{ObjectKind::made, 3, 9}, "Item_Bomb", 0, far}, kChannelOwnership);
  CHECK(h.session.stats().spawn_refused_far == 1);
  CHECK(messages_to<ObjectSpawn>(h, 1).size() == 2);
  CHECK(h.session.guard_refusals(3) == 2);
}

// design-boss-owner-model-0144 P3 (rule 4): a stun by a copy on any boss stays with its owner: the DAMAGE 0 goes to
// the owner's game, which replays the stun's hit record on its own boss (ReplayStuns), and no hand-over is asked, also
// not later (no stun retry). The way back (boss_stun_to_owner false) is the older tests' hand-over (stun_handover).
TEST_CASE("design-boss-owner-model-0144 P3: a stun by a copy keeps every boss with its owner, who gets the stun") {
  for (const char* boss : {"Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Morpha",
                           "Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Ganon", "Enemy_MiddleBoss_IronKnuckle_Nabooru"}) {
    CAPTURE(std::string(boss));
    TableHarness h(boss, quiet_config());
    REQUIRE(h.session.object_owner(placed(7)) == owned(1, 0));
    h.run(5 * kSecond);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}, HitRecord{}}, kChannelOwnership);
    CHECK(h.root_asks(1).empty());
    CHECK(messages_to<Damage>(h, 1).size() == 1);  // to the owner's game, which replays it
    CHECK(h.session.stats().boss_stun_kept == 1);
    CHECK(h.session.stats().boss_to_hitter == 0);
    h.run(3 * kSecond);  // (past boss_stun_retry_us: nothing asked again)
    CHECK(h.root_asks(1).empty());
    CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  }
}

TEST_CASE("design-boss-owner-model-0144 P3: the way back hands Gohma to her stunner, King Dodongo's row still keeps his") {
  {
    TableHarness h("Enemy_DungeonBoss_Gohma", stun_handover(quiet_config()));
    h.run(5 * kSecond);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    CHECK(h.session.stats().boss_stun_kept == 0);
  }
  {
    TableHarness h("Enemy_DungeonBoss_Dodongo", stun_handover(quiet_config()));
    h.run(5 * kSecond);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
    CHECK(h.root_asks(1).empty());
    CHECK(h.session.stats().boss_stun_kept == 1);
  }
}

// review-0144-ca: a stun with no hit record (an older game, a weak-point hit that moved no hit id) has nothing for the
// owner's game to replay (ReplayStuns skips it): with P3 on it takes the way back (the stunner gets the boss, where
// the stun is) instead of being lost; King Dodongo's row keeps his either way.
TEST_CASE("design-boss-owner-model-0144 P3: a stun without its hit record is handed to the stunner, not lost") {
  {
    TableHarness h("Enemy_DungeonBoss_PhantomGanon", quiet_config());
    h.run(5 * kSecond);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    CHECK(h.session.stats().boss_stun_kept == 0);
  }
  {
    TableHarness h("Enemy_DungeonBoss_Dodongo", quiet_config());
    h.run(5 * kSecond);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
    CHECK(h.root_asks(1).empty());
    CHECK(h.session.stats().boss_stun_kept == 1);
  }
}

// design-boss-sync-plus-0151 E1 (one fight owner, hits replayed): a steered boss stays with the player who fights it
// first for every stun by a copy, also one without its hit record (on 1beebb00b: handed to the stunner, review-0144-ca).
// The DAMAGE 0 still goes to the owner's game (one replay order); no hand-over is asked, also not later. A boss that is
// not steered (Phantom Ganon) keeps review-0144-ca's way; LICHII_COOP_BOSS_STUN_HANDOVER=1 (the key off) is the old path.
TEST_CASE("design-boss-sync-plus-0151 E1: a stun by a copy keeps a steered boss with its first fighter, record or not") {
  for (const char* boss : {"Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_Dodongo", "Enemy_DungeonBoss_Barinade",
                           "Enemy_DungeonBoss_Volvagia", "Enemy_DungeonBoss_Ganon"}) {
    for (const bool record : {false, true}) {
      CAPTURE(std::string(boss));
      CAPTURE(record);
      TableHarness h(boss, quiet_config());
      REQUIRE(h.session.object_owner(placed(7)) == owned(1, 0));
      h.run(5 * kSecond);
      h.clear();
      Damage d{0, placed(7), 0, 0, 0, {}, {}};
      if (record) d.hit_record = HitRecord{};
      h.receive(2, d, kChannelOwnership);
      CHECK(h.root_asks(1).empty());
      CHECK(messages_to<Damage>(h, 1).size() == 1);  // the one replay order, to the owner's game
      CHECK(h.session.stats().boss_stun_kept == 1);
      CHECK(h.session.stats().boss_stun_kept_unreplayed == (record ? 0u : 1u));
      CHECK(h.session.stats().boss_to_hitter == 0);
      h.run(3 * kSecond);  // (past boss_stun_retry_us: nothing asked again)
      h.receive(2, d, kChannelOwnership);  // the next stun: the same
      h.run(kSecond);
      CHECK(h.root_asks(1).empty());
      CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
    }
  }
}

TEST_CASE("design-boss-sync-plus-0151 E1: an unsteered boss and the fallback key hand a stun without record over") {
  {
    TableHarness h("Enemy_DungeonBoss_PhantomGanon", quiet_config());  // (not steered: review-0144-ca's way)
    h.run(5 * kSecond);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
  {
    SessionConfig config = quiet_config();
    config.boss_steered_stun_stays = false;  // LICHII_COOP_BOSS_STUN_HANDOVER=1
    TableHarness h("Enemy_DungeonBoss_Gohma", config);
    h.run(5 * kSecond);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    CHECK(h.session.stats().boss_stun_kept == 0);
  }
  {
    SessionConfig config = quiet_config();
    config.boss_steered_stun_stays = false;  // the key off: a stun WITH its record still stays (P3)
    TableHarness h("Enemy_DungeonBoss_Gohma", config);
    h.run(5 * kSecond);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}, HitRecord{}}, kChannelOwnership);
    CHECK(h.root_asks(1).empty());
    CHECK(h.session.stats().boss_stun_kept == 1);
  }
}

// design-boss-takeover-stuck-0153 P1: with one owner per boss (boss_one_owner, the default) a stun by a copy without its
// hit record moves no boss once its fight began, steered or not (on 02ed8ea15: a Lizalfos or a Flare Dancer went to
// whoever stunned its copy, and stood in the old owner's move). The first pick before the fight, a fight that ended and
// the key's way back still hand it over.
TEST_CASE("design-boss-takeover-stuck-0153 P1: a stun without its record moves no boss once its fight began") {
  for (const char* boss : {"Enemy_MiddleBoss_Lizalfos", "Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Morpha",
                           "Enemy_DungeonBoss_BongoBongo"}) {
    CAPTURE(std::string(boss));
    std::vector<std::string> lines;
    TableHarness h(boss, one_owner_config(), &lines);
    REQUIRE(h.session.object_owner(placed(7)) == owned(1, 0));
    h.run(5 * kSecond);  // the fight began in its owner's game
    h.clear();
    const Damage d{0, placed(7), 0, 0, 0, {}, {}};
    h.receive(2, d, kChannelOwnership);
    CHECK(h.root_asks(1).empty());
    CHECK(messages_to<Damage>(h, 1).size() == 1);  // still said to the owner's game
    CHECK(h.session.stats().boss_stun_kept == 1);
    CHECK(h.session.stats().boss_stun_kept_unreplayed == 1);
    CHECK(h.session.stats().boss_to_hitter == 0);
    h.run(3 * kSecond);  // (past boss_stun_retry_us: nothing asked again)
    h.receive(2, d, kChannelOwnership);
    h.run(kSecond);
    CHECK(h.root_asks(1).empty());
    CHECK(h.session.stats().boss_stun_kept_unreplayed == 2);
    CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
    for (int i = 0; i < 8; ++i) {  // the owner fights on, past the fight line's 30 s
      h.receive(1, ObjectSample{0, placed(7), 0, attack_state(10 - i % 2, false)}, kChannelObjectSamples);
      h.run(5 * kSecond);
    }
    CHECK(any_line(lines, "kept with the owner 2 (no hit record, lost 2)"));
    // Its owner unfit still hands it over.
    h.receive(1, DbnoStatus{0, DbnoState::downed, 400, 0, 0, 50}, kChannelSession);
    h.run(500'000);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
}

TEST_CASE("design-boss-takeover-stuck-0153 P1: before the fight, after it and with the key off the stunner still gets it") {
  const Damage d{0, placed(7), 0, 0, 0, {}, {}};
  {  // the key off (LICHII_COOP_BOSS_STUN_HANDOVER=1): handed over in the fight, as before
    SessionConfig config = one_owner_config();
    config.boss_steered_stun_stays = false;
    TableHarness h("Enemy_MiddleBoss_Lizalfos", config);
    h.run(5 * kSecond);
    h.clear();
    h.receive(2, d, kChannelOwnership);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    CHECK(h.session.stats().boss_stun_kept == 0);
  }
  {  // no fight any more: free again
    const SessionConfig config = one_owner_config();
    TableHarness h("Enemy_MiddleBoss_Lizalfos", config);
    h.run(config.boss_fight_lock_us + 5 * kSecond);
    h.clear();
    h.receive(2, d, kChannelOwnership);
    CHECK(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
  {  // its pre-battle wait: the first pick. The next stun, refused by the cooldown, is not asked again in the fight.
    TableHarness h("Enemy_MiddleBoss_Lizalfos", one_owner_config());
    const ObjectState wait = attack_state(11, false, "Pre_Battle_Wait");
    h.receive(1, ObjectSample{0, placed(7), 0, wait}, kChannelObjectSamples);
    h.run(500'000);
    h.clear();
    h.receive(2, d, kChannelOwnership);
    REQUIRE(h.root_asks(1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
    h.receive(1, HandoverState{0, placed(7), 0, wait}, kChannelOwnership);
    REQUIRE(h.session.object_owner(placed(7)) == owned(2, 1));
    h.receive(2, ObjectSample{0, placed(7), 1, wait}, kChannelObjectSamples);
    h.clear();
    h.run(250'000);
    h.receive(1, Damage{0, placed(7), 1, 0, 0, {}, {}}, kChannelOwnership);
    CHECK(h.session.stats().boss_stun_kept == 0);  // refused by the cooldown, kept to be asked again
    h.receive(2, ObjectSample{0, placed(7), 1, attack_state(11, false, "Walk")}, kChannelObjectSamples);
    h.run(3 * kSecond);
    CHECK(h.root_asks(2).empty());
    CHECK(h.session.object_owner(placed(7)) == owned(2, 1));
  }
}

TEST_CASE("automod: a flood of spawns the spawn guard refuses gets the game kicked by the server (public game)") {
  Harness h(public_config());
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2));
  REQUIRE_FALSE(join_keyed(h, 3, "Grief", 3));
  for (ConnectionId id : {1u, 2u, 3u}) h.receive(id, present_in("Graveyard", {}), kChannelOwnership);
  h.clear();
  for (std::uint64_t n = 1; n <= 20; ++n) {
    h.receive(3, ObjectSpawn{0, ObjectId{ObjectKind::made, 3, n}, "Npc_Malon", 0, state_at(1, 1)}, kChannelOwnership);
  }
  CHECK(h.session.guard_refusals(3) == 20);
  h.run(250'000);
  CHECK(h.session.player_count() == 2);
  CHECK(h.session.stats().auto_kicks == 1);
  CHECK(said(h, 1, "Grief was kicked by the server (too many refused spawns or world changes)"));
  // fix-client-disconnect-why-0152: the kicked game itself is told which guard took it out (before its REFUSED).
  CHECK(said(h, 3, "you were kicked by the server (too many refused spawns or world changes)"));
}

// fix-autokick-honest-world-changes-0151 (v0.15.0 report 1963): an honest guest cutting a big grass field fast went over
// the world-change rate; each refusal counted toward the auto-kick, so it was kicked and held out of the public game.
// Over the rate is refused, never toward the kick; far from its Link (impossible for an honest game) still is.
TEST_CASE("fix-autokick-honest-world-changes-0151: world changes over the rate are refused, not kicked, far ones kick") {
  SessionConfig config = public_config();
  config.reliable_per_second = 100'000;  // the guard sees each flood whole (not paced by the reliable budget first)
  Harness h(config);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2));
  REQUIRE_FALSE(join_keyed(h, 3, "Grief", 3));
  PlayerSample at_well = sample_in("BottomOfTheWell");
  at_well.position = Vec3{0.0f, 0.0f, 0.0f};
  for (ConnectionId id : {1u, 2u, 3u}) h.receive(id, at_well, kChannelPlayerSamples);
  h.clear();
  // Zelda cuts the grass well past the rate, burst after burst: refused over it, never kicked.
  std::uint64_t hash = 0x1000;
  for (int burst = 0; burst < 4; ++burst) {
    for (int i = 0; i < 100; ++i) {
      h.receive(2, WorldBreak{0, "BottomOfTheWell", hash++, {5.0f, 0.0f, 0.0f}, 0}, kChannelSession);
      h.receive(2, cut_at("BottomOfTheWell", 5), kChannelSession);
    }
    h.run(250'000);
  }
  CHECK(h.session.guard_refusals(2) > 20);
  CHECK(h.session.player_count() == 3);
  CHECK(h.session.stats().auto_kicks == 0);
  // Grief's breaks far from its Link: impossible for an honest game, so 20 of them kick it.
  for (std::uint64_t i = 0; i < 20; ++i) {
    h.receive(3, WorldBreak{0, "BottomOfTheWell", 0x9000 + i, {500.0f, 0.0f, 0.0f}, 0}, kChannelSession);
  }
  h.run(250'000);
  CHECK(h.session.player_count() == 2);
  CHECK(h.session.stats().auto_kicks == 1);
  CHECK(said(h, 1, "Grief was kicked by the server (too many refused spawns or world changes)"));
  // fix-client-disconnect-why-0152: the kicked game itself is told which guard took it out (before its REFUSED).
  CHECK(said(h, 3, "you were kicked by the server (too many refused spawns or world changes)"));
}

// fix-grass-far-refused-0152: a game could send the others' cuts back as its own, from across the scene (seen in player
// logs, rarely; report 2627's many far cuts fit our own boomerang left far away better: ServerTakes stops those).
// A cut the scene has already is a repeat, not a refusal; a new one far from its Link still counts.
TEST_CASE("fix-grass-far-refused-0152: another player's cuts sent back from afar never kick, new far ones do") {
  SessionConfig config = public_config();
  config.reliable_per_second = 100'000;
  Harness h(config);
  REQUIRE_FALSE(join_keyed(h, 1, "Link", 1));
  REQUIRE_FALSE(join_keyed(h, 2, "Zelda", 2));
  PlayerSample here = sample_in("InsideJabuJabuBelly");
  here.position = Vec3{0.0f, 0.0f, 0.0f};
  PlayerSample away = here;
  away.position = Vec3{500.0f, 0.0f, 0.0f};
  h.receive(1, here, kChannelPlayerSamples);
  h.receive(2, away, kChannelPlayerSamples);
  h.clear();
  for (int i = 0; i < 40; ++i) h.receive(1, cut_at("InsideJabuJabuBelly", static_cast<float>(i)), kChannelSession);
  for (int i = 0; i < 40; ++i) h.receive(2, cut_at("InsideJabuJabuBelly", static_cast<float>(i)), kChannelSession);
  h.run(250'000);
  CHECK(h.session.stats().grass_relayed == 40);
  CHECK(h.session.stats().grass_repeated == 40);
  CHECK(h.session.guard_refusals(2) == 0);
  CHECK(h.session.player_count() == 2);
  for (int i = 0; i < 20; ++i) h.receive(2, cut_at("InsideJabuJabuBelly", -1.0f - static_cast<float>(i)), kChannelSession);
  h.run(250'000);
  CHECK(h.session.player_count() == 1);
  CHECK(h.session.stats().auto_kicks == 1);
}

// design-deku-scrubs-231-0144: the Scrub Brothers' group root (object_presence::battle_manager on a non-boss): one
// game's manager runs the brothers; they move only to a game whose Link is in the fight (unready otherwise).
TEST_CASE("deku-scrubs-231: a puzzle root keeps its owner against a nearer player and a stun") {
  for (const bool bit : {false, true}) {
    CAPTURE(bit);
    OwnerHarness h;
    const std::uint8_t flags = bit ? object_presence::battle_manager : std::uint8_t{0};
    h.receive(1, flagged_present("Field", {placed(7)}, flags), kChannelOwnership);
    h.receive(2, flagged_present("Field", {placed(7)}, flags), kChannelOwnership);
    h.stand(1, 50);
    h.stand(2, 5);
    h.clear();
    h.run(5 * kSecond);
    CHECK((h.asks() == 0) == bit);  // a plain enemy goes to the near player after 3 s
    if (!bit) continue;
    h.receive(2, Damage{0, placed(7), 0, 0, 0, {}, {}}, kChannelOwnership);  // a stun from player 2
    h.run(250'000);
    CHECK(messages_to<Damage>(h, 1).size() == 1);  // still said to its owner
    CHECK(h.asks() == 0);
    CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  }
}

TEST_CASE("deku-scrubs-231: a puzzle root goes from an unready owner to a ready game, stays when all are unready") {
  const std::uint8_t bm = object_presence::battle_manager;
  const std::uint8_t un = object_presence::unready;
  {
    OwnerHarness h;
    h.receive(1, flagged_present("Field", {placed(7)}, static_cast<std::uint8_t>(bm | un)), kChannelOwnership);
    h.receive(2, flagged_present("Field", {placed(7)}, bm), kChannelOwnership);
    h.stand(1, 5);
    h.stand(2, 20);  // farther, but its Link is in the fight
    h.clear();
    h.run(250'000);
    CHECK(messages_to<HandoverAsk>(h, 1) == std::vector<HandoverAsk>{{placed(7), 0, 2}});
  }
  {
    OwnerHarness h;
    h.receive(1, flagged_present("Field", {placed(7)}, static_cast<std::uint8_t>(bm | un)), kChannelOwnership);
    h.receive(2, flagged_present("Field", {placed(7)}, static_cast<std::uint8_t>(bm | un)), kChannelOwnership);
    h.stand(1, 50);
    h.stand(2, 5);
    h.clear();
    h.run(5 * kSecond);
    CHECK(h.asks() == 0);  // nobody in the fight: the owner's waiting pop-ups show everywhere
  }
}

// Steam ways (design-direct-connection-0144 phase 1): a guest that joined any way says its Steam member (STEAM_HERE);
// with the host's helper ready the server answers STEAM_PATH (the host's member, a path, a fresh key) and tells the
// host's helper EXPECT; way probes signed with that key are answered, nothing else.
namespace {
constexpr std::uint64_t kMemberHost = 0x0110000100000101ull;

struct WaysRoom {
  std::vector<std::string> logs;
  Harness h;
  explicit WaysRoom(SessionConfig c = {}) : h(with_log(std::move(c), logs)) {
    h.join(1, "Host", enet_address(127, 0, 0, 1), 41000);   // the host's own game
    h.join(2, "Ann", enet_address(25, 1, 2, 3), 40404);     // straight in
    h.join(3, "Bob", enet_address(127, 0, 0, 1), 52003);    // a relay-room guest
    h.clear();
  }
  static SessionConfig with_log(SessionConfig c, std::vector<std::string>& logs) {
    c.log = [&logs](const std::string& line) { logs.push_back(line); };
    return c;
  }
};

std::array<std::uint8_t, kPathProbeBytes> ask(const SteamPath& p, std::uint32_t serial) {
  return encode_probe(PathProbe{ProbeKind::ask, p.path, serial, 777}, p.key);
}
}  // namespace

TEST_CASE("steam ways: STEAM_HERE gets STEAM_PATH once the host's helper is ready, its helper is told EXPECT and FORGET") {
  WaysRoom r;
  r.h.receive(2, SteamHere{kMemberA}, kChannelSession);
  r.h.run(1000);
  CHECK(messages_to<SteamPath>(r.h, 2).empty());   // (no host helper yet)
  CHECK(r.h.session.take_steam_orders().empty());
  r.h.session.set_steam_host(kMemberHost);
  r.h.run(1000);
  const auto to_a = messages_to<SteamPath>(r.h, 2);
  REQUIRE(to_a.size() == 1);
  CHECK(to_a[0].member == kMemberHost);
  CHECK(to_a[0].path != 0);
  CHECK(to_a[0].key != std::array<std::uint8_t, 32>{});
  CHECK(r.h.session.take_steam_orders() == std::vector<Session::SteamOrder>{{true, kMemberA}});
  r.h.receive(3, SteamHere{kMemberB}, kChannelSession);
  r.h.run(1000);
  const auto to_b = messages_to<SteamPath>(r.h, 3);
  REQUIRE(to_b.size() == 1);
  CHECK(to_b[0].path != to_a[0].path);
  CHECK(to_b[0].key != to_a[0].key);
  CHECK(r.h.session.take_steam_orders() == std::vector<Session::SteamOrder>{{true, kMemberB}});
  CHECK(messages_to<SteamPath>(r.h, 1).empty());
  CHECK(r.h.session.stats().steam_paths == 2);

  // Two guests with Steam in one place: offered a guest link by their members, whatever way each came in.
  for (ConnectionId id = 1; id <= 3; ++id) r.h.receive(id, sample_at("Field", 0.0f), kChannelPlayerSamples);
  r.h.run(250'000);
  const auto offers = messages_to<PeerOffer>(r.h, 2);
  REQUIRE(offers.size() == 1);
  CHECK(offers[0].member == kMemberB);
  CHECK(messages_to<PeerOffer>(r.h, 1).empty());

  // The same account a second time (the host's game, or another game of Ann's account): ignored.
  r.h.clear();
  r.h.receive(1, SteamHere{kMemberA}, kChannelSession);
  r.h.receive(1, SteamHere{kMemberHost}, kChannelSession);
  r.h.run(1000);
  CHECK(messages_to<SteamPath>(r.h, 1).empty());
  CHECK(r.h.session.stats().steam_here_ignored == 2);

  // Bob leaves: the host's helper forgets him. The host's helper goes: Ann's path is withdrawn.
  r.h.session.disconnected(3, r.h.now, "");
  r.h.run(1000);
  CHECK(r.h.session.take_steam_orders() == std::vector<Session::SteamOrder>{{false, kMemberB}});
  r.h.clear();
  r.h.session.set_steam_host(0);
  r.h.run(1000);
  REQUIRE(messages_to<SteamPath>(r.h, 2).size() == 1);
  CHECK(messages_to<SteamPath>(r.h, 2)[0] == SteamPath{});
  // No log line holds an address, a port or a member id.
  for (const std::string& line : r.logs) {
    CAPTURE(line);
    for (const char* bad : {"127.0.0.1", "25.1.2.3", "40404", "52003", "41000"}) CHECK(line.find(bad) == std::string::npos);
    for (const std::uint64_t m : {kMemberA, kMemberB, kMemberHost}) CHECK(line.find(std::to_string(m)) == std::string::npos);
  }
}

TEST_CASE("steam ways: a probe with the path's key and a fresh serial is answered, a wrong MAC, old serial or path gets nothing") {
  WaysRoom r;
  r.h.session.set_steam_host(kMemberHost);
  r.h.receive(2, SteamHere{kMemberA}, kChannelSession);
  r.h.run(1000);
  const auto paths = messages_to<SteamPath>(r.h, 2);
  REQUIRE(paths.size() == 1);
  const SteamPath p = paths[0];
  const auto a5 = ask(p, 5);
  const auto answer = r.h.session.answer_probe(a5);
  REQUIRE(answer.has_value());
  CHECK(answer->size() <= a5.size());   // never bigger than the ask
  const auto read = read_probe(*answer, p.key);
  REQUIRE(read.has_value());
  CHECK(read->kind == ProbeKind::answer);
  CHECK(read->serial == 5);
  CHECK(read->time == 777);
  CHECK_FALSE(r.h.session.answer_probe(a5).has_value());   // replayed
  CHECK(r.h.session.answer_probe(ask(p, 3)).has_value());  // a little older (the other way overtook it): once
  CHECK_FALSE(r.h.session.answer_probe(ask(p, 3)).has_value());
  auto bad = ask(p, 9);
  bad[kPathProbeBytes - 1] ^= 1;
  CHECK_FALSE(r.h.session.answer_probe(bad).has_value());
  SteamPath other = p;
  other.key[0] ^= 1;
  CHECK_FALSE(r.h.session.answer_probe(ask(other, 10)).has_value());   // not its key
  other = p;
  other.path = p.path + 100;
  CHECK_FALSE(r.h.session.answer_probe(ask(other, 11)).has_value());   // no such path
  CHECK_FALSE(r.h.session.answer_probe(encode_probe(PathProbe{ProbeKind::answer, p.path, 12, 1}, p.key)).has_value());
  CHECK(r.h.session.stats().path_probes == 2);
  CHECK(r.h.session.stats().path_probes_refused == 6);
  // The player left: its path answers nothing.
  r.h.session.disconnected(2, r.h.now, "");
  r.h.run(1000);
  CHECK_FALSE(r.h.session.answer_probe(ask(p, 20)).has_value());
}

TEST_CASE("steam ways (Addendum 0151): a public game offers STEAM_PATH and guest links, an official one guest links only, loopback is never the same network") {
  for (const bool dedicated : {false, true}) {
    CAPTURE(dedicated);
    SessionConfig c;
    c.dedicated = dedicated;
    WaysRoom r(c);
    if (!dedicated) {
      r.h.session.set_join_password(public_join_password("room-1"));   // (a public game with a hosting player)
      r.h.session.set_steam_host(kMemberHost);                         // (its host's helper said ME)
    }   // (the official game: no host helper, so no host member ever)
    r.h.receive(2, SteamHere{kMemberA}, kChannelSession);
    r.h.receive(3, SteamHere{kMemberB}, kChannelSession);
    for (ConnectionId id = 2; id <= 3; ++id) r.h.receive(id, sample_at("Field", 0.0f), kChannelPlayerSamples);
    r.h.run(250'000);
    CHECK(r.h.session.stats().steam_here_ignored == 0);
    if (dedicated) {
      CHECK(messages_to<SteamPath>(r.h, 2).empty());
      CHECK(messages_to<SteamPath>(r.h, 3).empty());
      CHECK(r.h.session.take_steam_orders().empty());
      CHECK(r.h.session.stats().steam_paths == 0);
    } else {
      REQUIRE(messages_to<SteamPath>(r.h, 2).size() == 1);
      CHECK(messages_to<SteamPath>(r.h, 2)[0].member == kMemberHost);
      REQUIRE(messages_to<SteamPath>(r.h, 3).size() == 1);
      CHECK(r.h.session.take_steam_orders() ==
            std::vector<Session::SteamOrder>{{true, kMemberA}, {true, kMemberB}});
    }
    // Two guests with Steam in one place: a guest link by their claims, in both.
    const auto to_a = messages_to<PeerOffer>(r.h, 2), to_b = messages_to<PeerOffer>(r.h, 3);
    REQUIRE(to_a.size() == 1);
    REQUIRE(to_b.size() == 1);
    CHECK(to_a[0].member == kMemberB);
    CHECK(to_b[0].member == kMemberA);
    CHECK(messages_to<PeerOffer>(r.h, 1).empty());
    for (const std::string& line : r.logs) {   // (no address or member id in any log line)
      CAPTURE(line);
      for (const std::uint64_t m : {kMemberA, kMemberB, kMemberHost}) CHECK(line.find(std::to_string(m)) == std::string::npos);
      for (const char* bad : {"127.0.0.1", "25.1.2.3", "40404", "52003"}) CHECK(line.find(bad) == std::string::npos);
    }
    // Two guests who both came in through the host's Steam link: offered a link in a private, public or official game.
    for (const bool open : {true, false}) {
      CAPTURE(open);
      SessionConfig k;
      k.dedicated = open && dedicated;
      Harness h(k);
      const std::uint32_t loopback = enet_address(127, 0, 0, 1);
      h.join(2, "Ann", loopback, 52001);
      h.join(3, "Bob", loopback, 52002);
      if (open && !dedicated) h.session.set_join_password(public_join_password("room-1"));
      h.session.set_steam_member(52001, kMemberA);
      h.session.set_steam_member(52002, kMemberB);
      for (ConnectionId id = 2; id <= 3; ++id) h.receive(id, sample_at("Field", 0.0f), kChannelPlayerSamples);
      h.run(250'000);
      CHECK(messages_to<PeerOffer>(h, 2).size() == 1u);
      CHECK(messages_to<PeerOffer>(h, 3).size() == 1u);
    }
  }
  // A Steam helper's port is 127.0.0.1: never a "same network" address (no join without the password through it).
  CHECK_FALSE(is_same_network(0x7f000001u));
  CHECK_FALSE(is_same_network(0x7f00002au));
}

// Addendum 0151 (phase C): the official game's two guests with Steam (their helpers' LINK ports, no host way) link up;
// one helper gone (STEAM_HERE 0): the link ends in both games and that pair is relayed by the server again.
TEST_CASE("steam ways (Addendum 0151): official game guests link over Steam, a helper gone puts the pair back on the relay") {
  SessionConfig c;
  c.dedicated = true;
  WaysRoom r(c);
  r.h.receive(2, SteamHere{kMemberA}, kChannelSession);
  r.h.receive(3, SteamHere{kMemberB}, kChannelSession);
  for (ConnectionId id = 2; id <= 3; ++id) r.h.receive(id, sample_at("Field", 0.0f), kChannelPlayerSamples);
  r.h.run(250'000);
  const auto to_a = messages_to<PeerOffer>(r.h, 2);
  REQUIRE(to_a.size() == 1);
  REQUIRE(messages_to<PeerOffer>(r.h, 3).size() == 1);
  CHECK(messages_to<SteamPath>(r.h, 2).empty());   // (no host way in the official game)
  const std::uint16_t link = to_a[0].link;
  r.h.receive(2, PeerLink{3, link, true}, kChannelSession);
  r.h.receive(3, PeerLink{2, link, true}, kChannelSession);
  r.h.clear();
  for (int i = 0; i < 3; ++i) {
    r.h.now += 33'000;
    r.h.receive(2, sample_at("Field", 1.0f), kChannelPlayerSamples);
    r.h.receive(3, sample_at("Field", 1.0f), kChannelPlayerSamples);
  }
  CHECK(samples_from(r.h, 3, 2) == 0);   // (over Steam)
  CHECK(samples_from(r.h, 2, 3) == 0);
  CHECK(samples_from(r.h, 1, 2) == 3);   // (everyone else by the server)
  // Ann's helper ends (Steam closed): her game says STEAM_HERE 0.
  r.h.clear();
  r.h.receive(2, SteamHere{0}, kChannelSession);
  r.h.run(250'000);
  CHECK(messages_to<PeerEnd>(r.h, 2).size() == 1);
  CHECK(messages_to<PeerEnd>(r.h, 3).size() == 1);
  r.h.clear();
  r.h.now += 33'000;
  r.h.receive(2, sample_at("Field", 2.0f), kChannelPlayerSamples);
  r.h.receive(3, sample_at("Field", 2.0f), kChannelPlayerSamples);
  CHECK(samples_from(r.h, 3, 2) == 1);   // (back on the relay)
  CHECK(samples_from(r.h, 2, 3) == 1);
  r.h.run(250'000);
  CHECK(messages_to<PeerOffer>(r.h, 2).empty());   // (no new offer without her Steam)
}

// fix-steam-host-no-steam-0151: one rule in every game kind. A guest's STEAM_HERE (sent only once its helper's guest
// link port exists) counts for PEER_OFFER whether a host has Steam or not; STEAM_PATH comes only from a host's member.
// A hosted (public or private) game whose host has no Steam behaves as the official one: its Steam guests link up.
TEST_CASE("steam ways: official, hosted and private games, host with or without Steam: guests link, STEAM_PATH only from a Steam host") {
  enum class Kind { official, public_host_steam, public_host_no_steam, private_host_steam, private_host_no_steam };
  for (const Kind kind : {Kind::official, Kind::public_host_steam, Kind::public_host_no_steam, Kind::private_host_steam,
                          Kind::private_host_no_steam}) {
    CAPTURE(static_cast<int>(kind));
    SessionConfig c;
    c.dedicated = kind == Kind::official;
    WaysRoom r(c);
    if (kind == Kind::public_host_steam || kind == Kind::public_host_no_steam) {
      r.h.session.set_join_password(public_join_password("room-1"));
    }
    const bool host_steam = kind == Kind::public_host_steam || kind == Kind::private_host_steam;
    if (host_steam) r.h.session.set_steam_host(kMemberHost);
    r.h.receive(2, SteamHere{kMemberA}, kChannelSession);
    r.h.receive(3, SteamHere{kMemberB}, kChannelSession);
    for (ConnectionId id = 1; id <= 3; ++id) r.h.receive(id, sample_at("Field", 0.0f), kChannelPlayerSamples);
    r.h.run(250'000);
    CHECK(r.h.session.stats().steam_here_ignored == 0);
    CHECK(messages_to<SteamPath>(r.h, 2).size() == (host_steam ? 1u : 0u));
    CHECK(messages_to<SteamPath>(r.h, 3).size() == (host_steam ? 1u : 0u));
    CHECK(r.h.session.stats().steam_paths == (host_steam ? 2u : 0u));
    const auto to_a = messages_to<PeerOffer>(r.h, 2), to_b = messages_to<PeerOffer>(r.h, 3);
    REQUIRE(to_a.size() == 1);
    REQUIRE(to_b.size() == 1);
    CHECK(to_a[0].member == kMemberB);
    CHECK(to_b[0].member == kMemberA);
    CHECK(messages_to<PeerOffer>(r.h, 1).empty());
    if (kind == Kind::public_host_no_steam || kind == Kind::private_host_no_steam) {
      // The host opens Steam later: both claims get their host way then, the guest link stays.
      r.h.clear();
      r.h.session.set_steam_host(kMemberHost);
      r.h.run(1000);
      CHECK(messages_to<SteamPath>(r.h, 2).size() == 1u);
      CHECK(messages_to<SteamPath>(r.h, 3).size() == 1u);
      CHECK(messages_to<PeerEnd>(r.h, 2).empty());
    }
    for (const std::string& line : r.logs) {
      CAPTURE(line);
      for (const std::uint64_t m : {kMemberA, kMemberB, kMemberHost}) CHECK(line.find(std::to_string(m)) == std::string::npos);
    }
  }
}

TEST_CASE("a boss's fire ring goes to the sender's place only, with its number") {
  ObjectHarness h;
  h.receive(1, sample_in("FireTemple"), kChannelPlayerSamples);
  h.receive(2, sample_in("FireTemple"), kChannelPlayerSamples);
  h.receive(3, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.clear();
  h.receive(1, BossRing{0, BossRingWhat::place, BossRingKind::ice, 42, 4, {-82.0f, 102.0f, 0.0f}}, kChannelSession);
  CHECK(messages_to<BossRing>(h, 2) ==
        std::vector<BossRing>{BossRing{1, BossRingWhat::place, BossRingKind::ice, 42, 4, {-82.0f, 102.0f, 0.0f}}});
  CHECK(messages_to<BossRing>(h, 3).empty());
  CHECK(messages_to<BossRing>(h, 1).empty());
}

TEST_CASE("a mirror body goes to the sender's place only (design-boss-darklink-morpha-0144 B2)") {
  ObjectHarness h;
  h.receive(1, sample_in("WaterTemple"), kChannelPlayerSamples);
  h.receive(2, sample_in("WaterTemple"), kChannelPlayerSamples);
  h.receive(3, sample_in("KokiriForest"), kChannelPlayerSamples);
  h.clear();
  const MirrorBody on{0, 1, kMirrorOn, "WaterTemple", {-77.9f, 125.5f, -61.0f}, 0.5f, "Wait", 3.0f};
  h.receive(1, on, kChannelPlayerSamples);
  const auto got = messages_to<MirrorBody>(h, 2);
  REQUIRE(got.size() == 1);
  CHECK(got.front().player_number == 1);
  CHECK(got.front().animation == "Wait");
  CHECK(messages_to<MirrorBody>(h, 3).empty());  // another place
  CHECK(messages_to<MirrorBody>(h, 1).empty());  // never back to its sender
  // Its off, on the session channel, the same way.
  h.clear();
  h.receive(1, MirrorBody{0, 1, 0, "WaterTemple", {}, 0.0f, "", 0.0f}, kChannelSession);
  REQUIRE(messages_to<MirrorBody>(h, 2).size() == 1);
  CHECK((messages_to<MirrorBody>(h, 2).front().flags & kMirrorOn) == 0);
  CHECK(messages_to<MirrorBody>(h, 3).empty());
}

// Steam ways phase 2 (design-direct-connection-0144 4.1, 4.4, 4.5): a MOVE signed with the path's key, a fresh serial,
// from one of the player's own two ways moves it; bans keep the address it connected from; a lost player stays
// EXPECTed for its rejoin over the Steam way, a left, kicked or banned one is forgotten at once.
TEST_CASE("steam ways: a MOVE from one of the player's two ways is taken, from anywhere else, replayed or unsigned nothing, bans keep the first address") {
  WaysRoom r;
  r.h.session.set_steam_host(kMemberHost);
  r.h.receive(2, SteamHere{kMemberA}, kChannelSession);
  r.h.run(1000);
  const auto paths = messages_to<SteamPath>(r.h, 2);
  REQUIRE(paths.size() == 1);
  const SteamPath p = paths[0];
  const std::uint32_t lo = enet_address(127, 0, 0, 1), ann = enet_address(25, 1, 2, 3);
  const auto move = [&p](std::uint32_t serial, const PathKey& key) {
    return encode_probe(PathProbe{ProbeKind::move, p.path, serial, 99}, key);
  };
  // No helper port names her member yet: 127.0.0.1 is nobody's Steam way.
  CHECK_FALSE(r.h.session.take_probe(move(1, p.key), lo, 52100).moved.has_value());
  CHECK_FALSE(r.h.session.steam_way_port(2).has_value());
  r.h.session.set_steam_member(52100, kMemberA);   // (the host helper's "PEER n in 52100 <member>")
  CHECK(r.h.session.steam_way_of(52100) == ConnectionId{2});
  CHECK(r.h.session.steam_way_port(2) == std::uint16_t{52100});
  CHECK_FALSE(r.h.session.steam_way_of(52003).has_value());   // (Bob's relay flow)
  CHECK_FALSE(r.h.session.steam_way_port(3).has_value());     // (no STEAM_HERE: no Steam way)

  auto t = r.h.session.take_probe(move(2, p.key), lo, 52100);
  REQUIRE(t.moved == ConnectionId{2});
  REQUIRE(t.reply.has_value());
  const auto moved = read_probe(*t.reply, p.key);
  REQUIRE(moved.has_value());
  CHECK(moved->kind == ProbeKind::moved);
  CHECK(moved->serial == 2);
  CHECK(t.reply->size() <= kPathProbeBytes);
  CHECK_FALSE(r.h.session.take_probe(move(2, p.key), lo, 52100).moved.has_value());                      // replayed
  CHECK_FALSE(r.h.session.take_probe(move(3, p.key), lo, 52003).moved.has_value());                      // Bob's port
  CHECK_FALSE(r.h.session.take_probe(move(4, p.key), enet_address(25, 1, 2, 4), 40404).moved.has_value());  // elsewhere
  PathKey wrong = p.key;
  wrong[5] ^= 1;
  CHECK_FALSE(r.h.session.take_probe(move(5, wrong), ann, 40404).moved.has_value());                     // not its key
  CHECK_FALSE(r.h.session.answer_probe(move(6, p.key)).has_value());   // (answer_probe: asks only)
  t = r.h.session.take_probe(move(7, p.key), ann, 40404);              // back to the address it connected from
  CHECK(t.moved == ConnectionId{2});
  t = r.h.session.take_probe(ask(p, 8), lo, 52100);                   // an ask on either way: an answer, no move
  CHECK_FALSE(t.moved.has_value());
  REQUIRE(t.reply.has_value());
  CHECK(read_probe(*t.reply, p.key)->kind == ProbeKind::answer);
  CHECK(r.h.session.stats().path_moves == 2);
  CHECK(std::count(r.logs.begin(), r.logs.end(), "player 2: moved to its Steam way") == 1);
  CHECK(std::count(r.logs.begin(), r.logs.end(), "player 2: moved back to its first way") == 1);

  // On her Steam way, banned: the helper forgets her at once (no rejoin hold), her first address stays banned, and she
  // cannot come back over the Steam way either.
  REQUIRE(r.h.session.take_probe(move(9, p.key), lo, 52100).moved == ConnectionId{2});
  CHECK(r.h.session.take_steam_orders() == std::vector<Session::SteamOrder>{{true, kMemberA}});
  r.h.receive(1, LobbyAction{LobbyActionKind::ban, 2}, kChannelSession);
  CHECK(r.h.session.take_steam_orders() == std::vector<Session::SteamOrder>{{false, kMemberA}});
  r.h.clear();
  r.h.connect(5, ann, 40999);
  r.h.receive(5, hello_from("Impa"), kChannelSession);
  CHECK(all_to<Refused>(r.h, 5) == std::vector<Refused>{Refused{RefuseReason::banned}});
  r.h.connect(6, lo, 52100);   // (the host helper's port for her member)
  r.h.receive(6, hello_from("Ann"), kChannelSession);
  CHECK(all_to<Refused>(r.h, 6) == std::vector<Refused>{Refused{RefuseReason::banned}});
  for (const std::string& line : r.logs) {
    CAPTURE(line);
    for (const char* bad : {"127.0.0.1", "25.1.2.3", "40404", "52100"}) CHECK(line.find(bad) == std::string::npos);
    CHECK(line.find(std::to_string(kMemberA)) == std::string::npos);
  }
}

TEST_CASE("steam ways: a lost player stays EXPECTed for its rejoin over the Steam way, left, or the hold over: FORGET") {
  SessionConfig c;
  c.silence_timeout_us = 120'000'000;   // (nobody else times out while the clock runs)
  c.steam_rejoin_hold_us = 2'000'000;
  WaysRoom r(c);
  r.h.session.set_steam_host(kMemberHost);
  r.h.receive(2, SteamHere{kMemberA}, kChannelSession);
  r.h.receive(3, SteamHere{kMemberB}, kChannelSession);
  r.h.run(1000);
  CHECK(r.h.session.take_steam_orders() == std::vector<Session::SteamOrder>{{true, kMemberA}, {true, kMemberB}});
  const auto later = [&r] {   // (61 s on; the host's game is heard, so only the one we drop is silent)
    r.h.now += 61'000'000;
    r.h.receive(1, sample_at("Field", 0.0f), kChannelPlayerSamples);
  };
  // Ann's connection is lost (nothing heard for a while): no FORGET yet.
  later();
  r.h.session.disconnected(2, r.h.now, "");
  r.h.run(1000);
  CHECK(r.h.session.take_steam_orders().empty());
  // Her game comes back over the Steam way (the helper's port names her member) and says STEAM_HERE: hers again.
  const std::uint32_t lo = enet_address(127, 0, 0, 1);
  r.h.session.set_steam_member(52100, kMemberA);
  r.h.join(6, "Ann", lo, 52100);
  r.h.receive(6, SteamHere{kMemberA}, kChannelSession);
  r.h.run(3'000'000);
  CHECK(messages_to<SteamPath>(r.h, 6).empty());   // (joined through Steam: that is its way)
  CHECK(r.h.session.take_steam_orders().empty());   // (the hold ran out: she owns the EXPECT)
  r.h.session.disconnected(6, r.h.now, "");   // she leaves: forgotten at once
  CHECK(r.h.session.take_steam_orders() == std::vector<Session::SteamOrder>{{false, kMemberA}});
  // Bob is lost and never comes back: forgotten when his hold is over.
  later();
  r.h.session.disconnected(3, r.h.now, "");
  r.h.run(1'000'000);
  CHECK(r.h.session.take_steam_orders().empty());
  r.h.run(1'500'000);
  CHECK(r.h.session.take_steam_orders() == std::vector<Session::SteamOrder>{{false, kMemberB}});
  // Dan's game says it joins again by itself (or the server dropped it): held too, though heard a moment ago.
  r.h.join(8, "Dan", enet_address(25, 1, 2, 10), 40501);
  r.h.receive(8, SteamHere{kMemberA}, kChannelSession);
  r.h.run(1000);
  CHECK(r.h.session.take_steam_orders() == std::vector<Session::SteamOrder>{{true, kMemberA}});
  r.h.session.disconnected(8, r.h.now, "", /*drop=*/true);
  r.h.run(1'000'000);
  CHECK(r.h.session.take_steam_orders().empty());
  r.h.run(1'500'000);
  CHECK(r.h.session.take_steam_orders() == std::vector<Session::SteamOrder>{{false, kMemberA}});
  // The host's helper gone: every hold with it (it forgot them all).
  r.h.join(7, "Cid", enet_address(25, 1, 2, 9), 40500);
  r.h.receive(7, SteamHere{kMemberB}, kChannelSession);
  r.h.run(1000);
  CHECK(r.h.session.take_steam_orders() == std::vector<Session::SteamOrder>{{true, kMemberB}});
  later();
  r.h.session.disconnected(7, r.h.now, "");
  r.h.session.set_steam_host(0);
  r.h.run(3'000'000);
  CHECK(r.h.session.take_steam_orders().empty());
}

TEST_CASE("fix-owner-deku-blocks-resync-0152: a player back from the title in the scene it left gets its world again") {
  ObjectHarness h;
  h.receive(1, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  h.receive(2, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  h.receive(1, rested("InsideTheDekuTree", 0x83, 4.0f), kChannelSession);
  h.receive(1, broke("InsideTheDekuTree", 0x0181), kChannelSession);
  h.clear();
  // The same scene again with no title between is no entry: nothing replayed.
  h.receive(2, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  CHECK(messages_to<WorldPlace>(h, 2).empty());
  // Player 2's game goes to the title (an empty listing, no scene) and its save loads back into the Deku Tree: the
  // first sample there is an entry, also before its first listing, and the block's rest and the web's break come.
  PlayerSample in_flight = sample_in("InsideTheDekuTree");
  in_flight.time = {h.now, 1};
  h.now += 20'000;
  h.receive(2, ObjectPresent{}, kChannelOwnership);
  h.clear();
  // fix-late-stamp-title-0152: its last sample before the title comes after the notice (another channel): it is
  // relayed, but does not put the player back in the scene, or the save load below would be no entry.
  h.receive(2, in_flight, kChannelPlayerSamples);
  CHECK(messages_to<WorldPlace>(h, 2).empty());
  CHECK(h.session.stats().late_samples == 1);
  h.now += 500'000;
  PlayerSample loaded = sample_in("InsideTheDekuTree");
  loaded.time = {h.now, 2};
  h.receive(2, loaded, kChannelPlayerSamples);
  CHECK(messages_to<WorldPlace>(h, 2) == std::vector<WorldPlace>{by(1, rested("InsideTheDekuTree", 0x83, 4.0f))});
  CHECK(messages_to<WorldBreak>(h, 2) == std::vector<WorldBreak>{by(1, broke("InsideTheDekuTree", 0x0181))});
  // Its first listing of the scene right after is no second entry.
  h.clear();
  h.receive(2, present_in("InsideTheDekuTree", {}), kChannelOwnership);
  CHECK(messages_to<WorldPlace>(h, 2).empty());
}

TEST_CASE("fix-owner-deku-blocks-resync-0152: a switch before the first sample after a same-scene save load is not late") {
  ObjectHarness h;
  h.receive(1, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  h.receive(2, sample_in("InsideTheDekuTree"), kChannelPlayerSamples);
  h.receive(2, ObjectPresent{}, kChannelOwnership);  // the title
  h.clear();
  SwitchState s;
  s.scene = "InsideTheDekuTree";
  s.name = "Obj_StepSwitch_A_05";
  s.place = {17.2f, 112.3f, -23.0f};
  s.plug = 0x1234abcdu;
  s.on = true;
  h.receive(2, s, kChannelSession);
  CHECK(messages_to<SwitchState>(h, 1).size() == 1);
  CHECK(h.session.stats().scene_relay_late == 0);
}

// design-boss-rally-0151 P-A: a copy's Link sent Phantom Ganon's rally ball back. The DAMAGE rally_return is a notice for
// the fight owner's game only: relayed once, no stun, no hand-over, no hit counted.
// fix-rally-ball-waits-for-player-0152: and rally_over (that ball ended there) the same way.
TEST_CASE("boss rally P-A: a rally_return DAMAGE goes to the fight owner once, never a stun or a hand-over") {
  for (const DamageCause cause : {DamageCause::rally_return, DamageCause::rally_over}) {
    std::vector<std::string> lines;
    TableHarness h("Enemy_DungeonBoss_PhantomGanon", quiet_config(), &lines);
    REQUIRE(h.session.object_owner(placed(7)) == owned(1, 0));
    h.run(5 * kSecond);
    h.clear();
    Damage d{0, placed(7), 0, 0, static_cast<std::uint8_t>(cause), {}, {}};
    d.rally = RallyReturn{0x1234u, 2, 7, 1.0f};
    h.receive(2, d, kChannelOwnership);
    const auto got = messages_to<Damage>(h, 1);
    REQUIRE(got.size() == 1);
    CHECK(got[0].rally == d.rally);
    CHECK(messages_to<Damage>(h, 2).empty());
    CHECK(h.session.stats().boss_stun_kept == 0);
    CHECK(h.session.stats().boss_to_hitter == 0);
    h.run(3 * kSecond);
    CHECK(h.root_asks(1).empty());
    CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  }
}

namespace {

// A game of another version (or game build) knocks once: HELLO, REFUSED, gone. Each knock is a new connection.
void knock_as(Harness& h, ConnectionId id, const std::string& name, int protocol, const std::string& build,
              const std::string& game_build = {}) {
  h.connect(id);
  Hello hello = hello_from(name);
  hello.protocol_version = static_cast<std::uint16_t>(protocol);
  hello.build_id = build;
  if (!game_build.empty()) hello.game_build_id = game_build;
  h.receive(id, hello, kChannelSession);
  h.session.disconnected(id, h.now);
  h.collect();
}

struct VersionLog {
  std::vector<std::string> lines;
  std::size_t count(const std::string& part) const {
    return static_cast<std::size_t>(std::count_if(lines.begin(), lines.end(), [&](const std::string& l) {
      return l.find(part) != std::string::npos;
    }));
  }
};

SessionConfig version_config(VersionLog& log) {
  SessionConfig config;
  config.silence_timeout_us = 4'000'000'000;
  config.log = [&log](const std::string& line) { log.lines.push_back(line); };
  return config;
}

void host_of(Harness& h, const std::string& build) {
  h.player_keys[1] = PlayerKey{1};   // (a public game takes no game without one)
  h.connect(1);
  Hello hello = hello_from("Link");
  hello.build_id = build;
  h.receive(1, hello, kChannelSession);
  REQUIRE(h.session.player_count() == 1);
  h.clear();
}

}  // namespace

TEST_CASE("a game of a newer version knocking 20 times: the host is told once, the log has one line and a count") {
  VersionLog log;
  Harness h(version_config(log));
  host_of(h, "Longshot v0.15.0");
  for (ConnectionId id = 2; id < 22; ++id) knock_as(h, id, "Zelda", kProtocolVersion + 1, "Longshot v0.15.1");
  CHECK(all_to<Refused>(h, 21) == std::vector<Refused>{Refused{RefuseReason::wrong_protocol_version}});   // (each is answered)
  CHECK(all_to<Chat>(h, 1) ==
        std::vector<Chat>{Chat{0, "Zelda could not join: their game is newer (v0.15.1) than yours (v0.15.0). Update your game."}});
  CHECK(log.count("refused a connection, reason 1") == 1);
  CHECK(h.session.stats().version_refused_again == 19);
  CHECK(log.count("more times") == 0);
  h.now += Session::kVersionToldUs;
  h.session.tick(h.now);
  h.collect();
  CHECK(log.count("refused the same game 19 more times, reason 1") == 1);
  // Later still: the host knows it already.
  knock_as(h, 30, "Zelda", kProtocolVersion + 1, "Longshot v0.15.1");
  CHECK(all_to<Chat>(h, 1).size() == 1);
}

TEST_CASE("a game of an older version: the host is told that they need to update, each player once") {
  VersionLog log;
  Harness h(version_config(log));
  host_of(h, "Longshot v0.15.1");
  for (ConnectionId id = 2; id < 6; ++id) {
    knock_as(h, id, id % 2 == 0 ? "Zelda" : "Mika", kProtocolVersion - 1, "Longshot v0.15.0");
  }
  CHECK(all_to<Chat>(h, 1) ==
        std::vector<Chat>{
            Chat{0, "Zelda could not join: their game is older (v0.15.0) than yours (v0.15.1): they need to update."},
            Chat{0, "Mika could not join: their game is older (v0.15.0) than yours (v0.15.1): they need to update."}});
  // Back with a third version, still not the host's: said, it is news.
  knock_as(h, 9, "Zelda", kProtocolVersion + 1, "Longshot v0.15.2");
  CHECK(all_to<Chat>(h, 1).size() == 3);
}

TEST_CASE("a version refusal with no readable or a hidden name says Someone, and a flood of names is capped") {
  VersionLog log;
  Harness h(version_config(log));
  host_of(h, "a test tool");
  h.connect(2);
  h.receive_raw(2, Bytes{1, 0, 2, 0, 1, 0}, kChannelSession);
  REQUIRE(all_to<Chat>(h, 1).size() == 1);
  CHECK(all_to<Chat>(h, 1)[0].text == "Someone could not join: their game is older than yours: they need to update.");
  knock_as(h, 3, "Li\xE2\x80\x8Bnk", 1, "x");
  CHECK(all_to<Chat>(h, 1).size() == 1);   // (a zero-width name: Someone again)
  for (ConnectionId id = 10; id < 110; ++id) knock_as(h, id, "N" + std::to_string(id), 1, "x");
  CHECK(all_to<Chat>(h, 1).size() == Session::kMaxVersionChats);
  CHECK(log.count("refused a connection, reason 1") <= Session::kMaxVersionTold + 1);
}

TEST_CASE("another game build tells the host once, and a knock before a host is in is told at the next one") {
  VersionLog log;
  Harness h(version_config(log));
  knock_as(h, 50, "Zelda", kProtocolVersion + 1, "Longshot v0.15.1");   // (Host.bat's window, nobody in yet)
  host_of(h, "Longshot v0.15.0");
  knock_as(h, 51, "Zelda", kProtocolVersion + 1, "Longshot v0.15.1");
  CHECK(all_to<Chat>(h, 1).size() == 1);
  for (ConnectionId id = 2; id < 6; ++id) knock_as(h, id, "Mika", kProtocolVersion, "Longshot v0.15.0", "0000000000000000");
  const auto chats = all_to<Chat>(h, 1);
  REQUIRE(chats.size() == 2);
  CHECK(chats[1].text ==
        "Mika could not join: their Ocarina of Time is another version than yours. Both games need the same one.");
  CHECK(log.count("refused a connection, reason 2") == 1);
}

TEST_CASE("a dedicated server tells nobody in the game and logs a version refusal once per name per 10 minutes") {
  VersionLog log;
  SessionConfig config = version_config(log);
  config.public_game = true;
  config.dedicated = true;
  Harness h(config);
  host_of(h, "Longshot v0.15.1");
  for (ConnectionId id = 2; id < 12; ++id) knock_as(h, id, "Zelda", kProtocolVersion - 1, "Longshot v0.15.0");
  CHECK(all_to<Chat>(h, 1).empty());
  CHECK(log.count("refused a connection, reason 1") == 1);
  h.now += Session::kVersionToldUs;
  h.session.tick(h.now);
  h.collect();
  CHECK(log.count("refused the same game 9 more times") == 1);
  knock_as(h, 20, "Zelda", kProtocolVersion - 1, "Longshot v0.15.0");
  CHECK(log.count("refused a connection, reason 1") == 2);
}

// design-cool-abilities-owner-request-0152: an area ability on a copy asks the owner's game for a condition: relayed to
// the owner only, no stun hand-over (a plain DAMAGE of 0 there is one: "ai-stuns").
TEST_CASE("area conditions: a DAMAGE area cause goes to the owner only, never a stun or a hand-over") {
  // (and a copy drawn by the sender's hookshot: fix-boss-core-hookshot-0152)
  for (const DamageCause cause : {DamageCause::area_burn, DamageCause::area_freeze, DamageCause::area_stun,
                                  DamageCause::hook_pull, DamageCause::hook_drop}) {
    CAPTURE(static_cast<int>(cause));
    OwnerHarness h;
    h.join(3, "Saria");
    h.receive(3, present_in("Field", {placed(7)}), kChannelOwnership);
    h.stand(1, 4);
    h.stand(2, 6);
    h.clear();
    h.receive(2, Damage{0, placed(7), 0, 0, static_cast<std::uint8_t>(cause), {}, {}}, kChannelOwnership);
    const auto got = messages_to<Damage>(h, 1);
    REQUIRE(got.size() == 1);
    CHECK(got[0].cause == static_cast<std::uint8_t>(cause));
    CHECK(got[0].player_number == 2);
    CHECK(messages_to<Damage>(h, 2).empty());
    CHECK(messages_to<Damage>(h, 3).empty());
    CHECK(h.asks() == 0);
    CHECK(h.session.stats().stun_to_stunner == 0);
    CHECK(h.session.object_owner(placed(7)) == owned(1, 0));
  }
}
