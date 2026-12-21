// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
#include "link.hpp"

#include <chrono>
#include <sstream>

#include "code.hpp"

namespace sqsl {

std::vector<std::string> split_words(const std::string& line) {
  std::vector<std::string> out;
  std::istringstream in(line);
  std::string w;
  while (in >> w) out.push_back(w);
  return out;
}

namespace {
constexpr std::size_t kMaxDatagram = 4096;
constexpr int kReceiveBatch = 64;

bool parse_port(const std::string& s, std::uint16_t& out) {
  if (s.empty() || s.size() > 5) return false;
  unsigned v = 0;
  for (const char c : s) {
    if (c < '0' || c > '9') return false;
    v = v * 10 + static_cast<unsigned>(c - '0');
  }
  if (v == 0 || v > 65535) return false;
  out = static_cast<std::uint16_t>(v);
  return true;
}

// A room name as the relay takes it (letters, digits, - and _): one word of a FRIEND line.
bool room_word_ok(const std::string& s) {
  if (s.empty() || s.size() > 64) return false;
  for (const char c : s) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    if (!ok) return false;
  }
  return true;
}

// A name from Steam on one line of its own: control characters become spaces, the ends trimmed.
std::string one_line(const std::string& s) {
  std::string out;
  for (const char c : s) out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
  const auto first = out.find_first_not_of(' ');
  if (first == std::string::npos) return {};
  return out.substr(first, out.find_last_not_of(' ') - first + 1);
}

// A Steam id written in decimal (lobby data "owner"); 0 for anything else.
SteamId parse_id(const std::string& s) {
  if (s.empty() || s.size() > 20) return 0;
  SteamId v = 0;
  for (const char c : s) {
    if (c < '0' || c > '9') return 0;
    const SteamId d = static_cast<SteamId>(c - '0');
    if (v > (~SteamId{0} - d) / 10) return 0;
    v = v * 10 + d;
  }
  return v;
}

bool parse_lobby_type(const std::string& s, LobbyType& out) {
  if (s == "friends") out = LobbyType::kFriends;
  else if (s == "public") out = LobbyType::kPublic;
  else if (s == "invisible") out = LobbyType::kInvisible;
  else if (s == "private") out = LobbyType::kPrivate;
  else return false;
  return true;
}
}  // namespace

Link::Link(SteamPort& steam, LinkConfig config) : steam_(steam), config_(std::move(config)), buf_(kMaxDatagram) {}

Link::~Link() {
  if (!done_) quit("");
}

std::uint64_t Link::now() const {
  if (config_.now_ms) return config_.now_ms();
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count());
}

void Link::say(const std::string& line) const {
  if (config_.say) config_.say(line);
}

void Link::log(const std::string& line) const {
  if (config_.log) config_.log(line);
}

void Link::send_text(SteamId peer, const std::string& text, bool reliable) {
  steam_.send(peer, kControlChannel, text.data(), text.size(), reliable);
}

void Link::fail(const std::string& why) {
  say("FAIL " + why);
  log("fail: " + why);
  quit("");
}

void Link::quit(const std::string& why) {
  if (done_) return;
  for (auto& [id, p] : peers_) {
    send_text(id, "BYE", true);
    steam_.close(id);
  }
  peers_.clear();
  for (const auto& [id, until] : refused_) steam_.close(id);
  refused_.clear();
  for (const auto& [number, member] : links_) steam_.close(member);
  links_.clear();
  link_sock_.close();
  if (owner_ != 0) {
    send_text(owner_, "BYE", true);
    steam_.close(owner_);
  }
  if (lobby_ != 0) steam_.leave_lobby(lobby_);
  steam_.clear_status();
  game_sock_.close();
  if (!why.empty()) log(why);
  say("BYE");
  done_ = true;
}

void Link::command(const std::string& line) {
  const std::vector<std::string> words = split_words(line);
  if (words.empty() || done_) return;
  if (words[0] == "QUIT") {
    quit("the game said QUIT");
  } else if (words[0] == "HOST") {
    host(words);
  } else if (words[0] == "JOIN") {
    join(words);
  } else if (words[0] == "FRIENDS") {
    friends();
  } else if (words[0] == "MEET") {
    meet(words);
  } else if (words[0] == "DIAL") {
    dial(words);
  } else if (words[0] == "LINK") {
    link_ask();
  } else if (words[0] == "EXPECT") {
    expect(words, true);
  } else if (words[0] == "FORGET") {
    expect(words, false);
  }
}

// Steam ways (design-direct-connection-0144). A guest that joined another way (invite code, room, address) says MEET
// <protocol>: no lobby is entered; "ME <member>" tells the game its own Steam id (the game hands it to the server,
// sealed). DIAL <member> (the host's, from the server) says HELLO to that member as a Steam code guest does to its
// lobby's owner, and on WELCOME "OPEN <game port> <link port>" as today. The host's helper takes HELLO and sessions
// from EXPECTed members as from its lobby's members; FORGET ends that (and such a player's tunnel).
void Link::meet(const std::vector<std::string>& words) {
  if (mode_ != Mode::kIdle) return;
  if (words.size() >= 2) want_proto_ = words[1];
  mode_ = Mode::kMet;
  steam_.set_status("Squadala co-op: playing");
  say("ME " + std::to_string(steam_.self()));
  log("Steam way: waiting for the host's Steam id");
}

// Guest links (design-direct-connection-0144 Addendum 0151; fix-steam-host-no-steam-0151: asked by every game right after
// ME, so its Steam id reaches the server only where a link can come up). With no host to dial (the official game, a
// host without Steam) there is no DIAL and no OPEN. LINK, after MEET, opens the guest link port at once and
// says "LINK <port>" ("NO LINK <why>" without one); links then come up as under OPEN (link_step, a named member's
// session accepted). A later DIAL's OPEN names this same port.
void Link::link_ask() {
  if (mode_ != Mode::kMet) return;
  std::string why;
  if (!link_sock_.is_open() && !link_sock_.open(0, why)) {
    log("no guest link port: " + why);
    say("NO LINK " + why);
    return;
  }
  say("LINK " + std::to_string(link_sock_.port()));
  log("Steam way: guest links open, no host to dial");
}

void Link::dial(const std::vector<std::string>& words) {
  if (mode_ != Mode::kMet) return;
  const SteamId member = words.size() >= 2 ? parse_id(words[1]) : 0;
  if (member == 0 || member == steam_.self()) {
    log("Steam way: not a host to dial");
    return;
  }
  owner_ = member;
  mode_ = Mode::kHello;
  hello_since_ = now();
  hello_at_ = 0;
  host_heard_ = 0;
  log("Steam way: saying hello to the host");
}

// A dialled way that ended (no answer, the host's BYE, a minute of silence): back to kMet, the game told "NO WAY", so
// its session goes on over the way it joined by, and a later DIAL may try again.
void Link::way_lost(const std::string& why) {
  for (const auto& [number, member] : links_) steam_.close(member);
  links_.clear();
  link_pending_.clear();
  link_sock_.close();
  link_game_port_ = 0;
  game_sock_.close();
  game_port_ = 0;
  if (owner_ != 0) steam_.close(owner_);
  owner_ = 0;
  host_ping_ = Ping{};
  mode_ = Mode::kMet;
  say("NO WAY " + why);
  log("Steam way: " + why);
}

void Link::expect(const std::vector<std::string>& words, bool on) {
  const SteamId member = words.size() >= 2 ? parse_id(words[1]) : 0;
  if (member == 0 || member == steam_.self()) return;
  if (on) {
    // Steam friends only (design-lobby-sections-0144 phase 2): the lobby, behind the friend check, is the one door;
    // a Steam way never lets a member in past it.
    if (friends_only_) {
      log("Steam friends only: a Steam way's EXPECT is ignored");
      return;
    }
    expected_.insert(member);
    pending_.erase(member);
    if (mode_ == Mode::kHosting) steam_.accept(member);   // (it may have called already, before the server's word)
    return;
  }
  expected_.erase(member);
  pending_.erase(member);
  const auto it = peers_.find(member);
  if (it == peers_.end() || (lobby_ != 0 && steam_.lobby_member(lobby_, member))) return;
  say("PEER " + std::to_string(it->second.number) + " out " + std::to_string(it->second.sock.port()));
  send_text(member, "BYE", true);
  steam_.close(member);
  peers_.erase(it);
}

bool Link::may_call(SteamId peer) const {
  return (!friends_only_ && expected_.count(peer) != 0) || (lobby_ != 0 && steam_.lobby_member(lobby_, peer));
}

void Link::host(const std::vector<std::string>& words) {
  if (mode_ != Mode::kIdle) return;
  // HOST <port> <kind> <protocol> <room or -> [name] (design-lobby-sections-0144: the room, a public game's only;
  // kind friendsonly, phase 2: a friends lobby whose door lets in only this host's own Steam friends)
  friends_only_ = words.size() >= 3 && words[2] == "friendsonly";
  if (friends_only_) lobby_type_ = LobbyType::kFriends;
  if (words.size() < 5 || !parse_port(words[1], server_port_) ||
      (!friends_only_ && !parse_lobby_type(words[2], lobby_type_))) {
    fail("bad HOST line");
    return;
  }
  if (friends_only_ && !steam_.can_check_friends()) {   // (never an open lobby in its place)
    fail("Steam friends only needs a newer Steam");
    return;
  }
  proto_ = words[3];
  host_room_ = lobby_type_ == LobbyType::kPublic && room_word_ok(words[4]) ? words[4] : std::string();
  for (std::size_t i = 5; i < words.size(); ++i) {
    if (!host_name_.empty()) host_name_ += ' ';
    host_name_ += words[i];
  }
  mode_ = Mode::kCreating;
  // A public game's lobby is a friends lobby too (owner 12-17: Steam's links only where players know each other): a
  // public one is in Steam's lobby search, where any stranger's program reads its host's Steam id and room. Strangers
  // join it from the public list, through the relay; the host's friends see it in Friends as before (kind p).
  steam_.create_lobby(lobby_type_ == LobbyType::kPublic ? LobbyType::kFriends : lobby_type_,
                      static_cast<int>(config_.max_peers) + 1);
  log("asking Steam for a lobby");
}

void Link::join(const std::vector<std::string>& words) {
  if (mode_ != Mode::kIdle) return;
  const auto lobby = words.size() >= 2 ? parse_steam_code(words[1]) : std::nullopt;
  if (!lobby) {
    fail("that is not a Steam code (S- and 13 letters or digits)");
    return;
  }
  if (words.size() >= 3) want_proto_ = words[2];
  lobby_ = *lobby;
  mode_ = Mode::kEntering;
  steam_.join_lobby(lobby_);
  log("entering the lobby of " + words[1]);
}

// Steam friends (design-steam-relay-0144 phase 2; design-lobby-sections-0144 phase 1): the friends playing App 480 in a
// lobby; each lobby's data is asked (never entered) and only a Squadala co-op lobby is said: "FRIEND <steam code>
// <protocol> <kind> <room or -> <Steam name>" (kind f a friends' game, p a public one with its room, o Steam friends
// only), said only when the lobby's HOST (its data "owner") is one of this player's friends seen in it, by that
// friend's Steam name: a friend who is a guest in a stranger's game is not a friend's game. The host is always in its
// own lobby, so no friend's game is missed. Then "FRIENDS <count>". Nothing is joined: the game picks one and joins it
// with JOIN as a typed code.
void Link::friends() {
  if (mode_ != Mode::kIdle) return;
  list_wait_.clear();
  listed_ = 0;
  mode_ = Mode::kListing;
  list_until_ = now() + config_.list_wait_ms;
  std::vector<SteamId> cached;
  for (const FriendInLobby& f : steam_.friends_in_lobbies()) {
    if (f.lobby == 0 || f.id == 0) continue;
    const bool asked = list_wait_.count(f.lobby) != 0;
    const std::string name = one_line(f.name);
    list_wait_[f.lobby][f.id] = name.empty() ? std::string("?") : name;
    // (Steam answers with a kLobbyData event; data it already holds is read at once; one ask a lobby)
    if (!asked && !steam_.request_lobby_data(f.lobby)) cached.push_back(f.lobby);
  }
  log("Steam friends: " + std::to_string(list_wait_.size()) + " in a Spacewar lobby");
  for (const SteamId lobby : cached) list_answer(lobby, true);
  if (mode_ == Mode::kListing && list_wait_.empty()) list_end();
}

void Link::list_answer(SteamId lobby, bool ok) {
  const auto it = list_wait_.find(lobby);
  if (it == list_wait_.end()) return;
  if (ok && steam_.lobby_data(lobby, kLobbyTag) == "1") {
    std::string proto = steam_.lobby_data(lobby, "proto");
    if (proto.empty() || proto.find_first_not_of("0123456789") != std::string::npos) proto = "0";
    std::string kind = steam_.lobby_data(lobby, "kind");
    if (kind != "p" && kind != "o") kind = "f";   // (an older host's lobby: a friends' game)
    std::string room = kind == "p" ? steam_.lobby_data(lobby, "room") : std::string();
    if (!room_word_ok(room)) room = "-";
    const auto host = it->second.find(parse_id(steam_.lobby_data(lobby, "owner")));
    if (host != it->second.end()) {
      say("FRIEND " + steam_code(lobby) + " " + proto + " " + kind + " " + room + " " + host->second);
      ++listed_;
    }
  }
  list_wait_.erase(it);
  if (list_wait_.empty()) list_end();
}

void Link::list_end() {
  list_wait_.clear();
  mode_ = Mode::kIdle;
  say("FRIENDS " + std::to_string(listed_));
}

void Link::on_event(const SteamEvent& e) {
  switch (e.kind) {
    case SteamEvent::Kind::kLobbyData:
      if (mode_ == Mode::kListing) list_answer(e.id, e.ok);
      return;
    case SteamEvent::Kind::kLobbyCreated:
      if (mode_ != Mode::kCreating) return;
      if (!e.ok || e.id == 0) {
        fail("Steam did not make a lobby");
        return;
      }
      lobby_ = e.id;
      steam_.set_lobby_data(lobby_, kLobbyTag, "1");
      steam_.set_lobby_data(lobby_, "proto", proto_);
      if (!host_name_.empty()) steam_.set_lobby_data(lobby_, "name", host_name_);
      // (design-lobby-sections-0144: the host's own Steam id, so a friend's list says only games its friends HOST and a
      // guest knows the host still holds the lobby; the kind; a public game's room, already public, so a friend joins
      // it with the room's public password)
      steam_.set_lobby_data(lobby_, "owner", std::to_string(steam_.self()));
      steam_.set_lobby_data(lobby_, "kind", friends_only_ ? "o" : lobby_type_ == LobbyType::kPublic ? "p" : "f");
      if (lobby_type_ == LobbyType::kPublic && !host_room_.empty()) steam_.set_lobby_data(lobby_, "room", host_room_);
      steam_.set_status("Squadala co-op: hosting");
      mode_ = Mode::kHosting;
      say("READY " + steam_code(lobby_));
      say("ME " + std::to_string(steam_.self()));   // (Steam ways: the host's server hands it to guests, sealed)
      log("lobby ready");
      return;
    case SteamEvent::Kind::kLobbyEntered: {
      if (mode_ != Mode::kEntering) return;
      if (!e.ok) {
        lobby_ = 0;
        fail("Steam did not let this game into that lobby (a wrong code, the host left, or not friends)");
        return;
      }
      if (steam_.lobby_data(lobby_, kLobbyTag) != "1") {
        fail("that Steam code is not a Squadala co-op game");
        return;
      }
      const std::string proto = steam_.lobby_data(lobby_, "proto");
      if (!want_proto_.empty() && !proto.empty() && proto != want_proto_) {
        fail("the host plays another co-op version (protocol " + proto + ", this game " + want_proto_ + ")");
        return;
      }
      owner_ = steam_.lobby_owner(lobby_);
      if (owner_ == 0 || owner_ == steam_.self()) {
        fail("that lobby has no host");
        return;
      }
      if (parse_id(steam_.lobby_data(lobby_, "owner")) != owner_) {   // (Steam hands a lobby to a guest when its host goes)
        fail("the host left that game");
        return;
      }
      steam_.set_status("Squadala co-op: playing");
      mode_ = Mode::kHello;
      hello_since_ = now();
      hello_at_ = 0;
      log("in the lobby: saying hello to the host");
      return;
    }
    case SteamEvent::Kind::kSessionRequest:
      if (mode_ == Mode::kHosting && may_call(e.id)) {
        steam_.accept(e.id);
      } else if (mode_ == Mode::kHosting) {
        pending_[e.id] = now() + config_.pending_ms;
      } else if ((mode_ == Mode::kHello || mode_ == Mode::kOpen) && e.id == owner_) {
        steam_.accept(e.id);
      } else if ((mode_ == Mode::kOpen || (mode_ == Mode::kMet && link_sock_.is_open())) && e.id != steam_.self()) {
        // Another guest (a guest link): only once the game's OPEN names it (the server offered it). No lobby needed
        // (design-direct-connection-0144): a guest that joined by invite code or room shares none.
        bool named = false;
        for (const auto& [number, member] : links_) named = named || member == e.id;
        if (named) {
          steam_.accept(e.id);
        } else {
          link_pending_[e.id] = now() + config_.pending_ms;
        }
      }
      return;
    case SteamEvent::Kind::kSessionFailed:
      if (e.id == owner_) log("the Steam session to the host broke; it restarts with the next datagram");
      return;
  }
}

void Link::on_control(SteamId peer, const std::string& text) {
  const std::uint64_t t = now();
  if (text.rfind("PING ", 0) == 0) {
    send_text(peer, "PONG " + text.substr(5), false);
    return;
  }
  if (mode_ == Mode::kHosting) {
    auto it = peers_.find(peer);
    if (text == kHello) {
      if (it == peers_.end()) {
        if (!may_call(peer)) return;   // only this lobby's members and the members the server said EXPECT
        // Steam friends only (design-lobby-sections-0144 phase 2): the one check place. Not this host's immediate
        // friend: told so, no socket, no PEER; its session closes a moment later (host_step), once NOTFRIEND is out.
        if (friends_only_ && !steam_.is_friend(peer)) {
          send_text(peer, "NOTFRIEND", true);
          if (refused_.emplace(peer, t + config_.refused_close_ms).second) {
            log("a Steam player who is not this host's Steam friend was turned away");
          }
          return;
        }
        if (peers_.size() >= config_.max_peers) {
          send_text(peer, "FULL", true);
          return;
        }
        Peer p;
        std::string why;
        if (!p.sock.open(0, why)) {
          log("no socket for a Steam player: " + why);
          return;
        }
        p.number = next_number_++;
        p.last_ms = t;
        it = peers_.emplace(peer, std::move(p)).first;
        say("PEER " + std::to_string(it->second.number) + " in " + std::to_string(it->second.sock.port()) + " " +
            std::to_string(peer));
      }
      it->second.last_ms = t;
      send_text(peer, kWelcome, true);
    } else if (it != peers_.end()) {
      it->second.last_ms = t;
      if (text.rfind("PONG ", 0) == 0) {
        pong(it->second.ping, text, t);
      } else if (text == "BYE") {
        say("PEER " + std::to_string(it->second.number) + " out " + std::to_string(it->second.sock.port()));
        steam_.close(peer);
        peers_.erase(it);
      }
    }
    return;
  }
  if (peer != owner_) return;
  host_heard_ = t;
  if (text == kWelcome && mode_ == Mode::kHello) {
    std::string why;
    if (!game_sock_.open(config_.guest_port, why)) {
      fail(why);
      return;
    }
    mode_ = Mode::kOpen;
    std::string link_why;
    if (link_sock_.is_open() || link_sock_.open(0, link_why)) {   // (guest links; LINK's port kept; without one the game never answers an offer)
      say("OPEN " + std::to_string(game_sock_.port()) + " " + std::to_string(link_sock_.port()));
    } else {
      log("no guest link port: " + link_why);
      say("OPEN " + std::to_string(game_sock_.port()));
    }
    log("the host let this game in");
  } else if (text == "FULL") {
    if (lobby_ == 0) way_lost("the host's game is full"); else fail("the host's game is full");
  } else if (text == "NOTFRIEND") {
    if (lobby_ == 0) way_lost("this game lets in only its host's Steam friends"); else fail("this game lets in only its host's Steam friends");
  } else if (text == "BYE") {
    if (lobby_ == 0) way_lost("the host ended the Steam way"); else fail("the host ended the game");
  } else if (text.rfind("PONG ", 0) == 0) {
    pong(host_ping_, text, t);
  }
}

void Link::pong(Ping& ping, const std::string& text, std::uint64_t t) {
  if (ping.sent_at == 0 || text != "PONG " + std::to_string(ping.serial)) return;   // (a late answer to an older one)
  ping.total_ms += t - ping.sent_at;
  ++ping.count;
  ping.sent_at = 0;
}

void Link::ping_step(SteamId peer, Ping& ping, const std::string& who, std::uint64_t t) {
  if (ping.said_at == 0) ping.said_at = t;
  const bool waiting = ping.sent_at != 0 && t - ping.sent_at <= 5000;   // (one lost: a new one after 5 s)
  if (!waiting && (ping.last_sent == 0 || t - ping.last_sent >= config_.ping_every_ms)) {
    ping.sent_at = ping.last_sent = t;
    send_text(peer, "PING " + std::to_string(++ping.serial), false);
  }
  if (t - ping.said_at >= config_.ping_say_ms) {
    ping.said_at = t;
    if (ping.count > 0) say("PING " + who + " " + std::to_string(ping.total_ms / ping.count));
    ping.total_ms = ping.count = 0;
  }
}

void Link::host_step(std::uint64_t t) {
  // Players refused by Steam friends only: their session ends once NOTFRIEND had its time to arrive.
  for (auto it = refused_.begin(); it != refused_.end();) {
    if (t >= it->second) {
      steam_.close(it->first);
      it = refused_.erase(it);
    } else {
      ++it;
    }
  }
  // Sessions asked before the asker showed in the lobby.
  for (auto it = pending_.begin(); it != pending_.end();) {
    if (may_call(it->first)) {
      steam_.accept(it->first);
      it = pending_.erase(it);
    } else if (t > it->second) {
      it = pending_.erase(it);
    } else {
      ++it;
    }
  }
  std::vector<SteamMessage> got;
  steam_.receive(kDataChannel, got, kReceiveBatch);
  for (const SteamMessage& m : got) {
    auto it = peers_.find(m.peer);
    if (it == peers_.end()) continue;   // no HELLO yet: nothing goes to the server
    it->second.last_ms = t;
    it->second.sock.send_to(server_port_, m.data.data(), m.data.size());
  }
  for (auto it = peers_.begin(); it != peers_.end();) {
    Peer& p = it->second;
    std::uint16_t from = 0;
    for (int n = 0; n < kReceiveBatch; ++n) {
      const int size = p.sock.receive(buf_.data(), buf_.size(), from);
      if (size == -1) break;
      if (size < 0 || from != server_port_) continue;
      steam_.send(it->first, kDataChannel, buf_.data(), static_cast<std::size_t>(size), false);
    }
    ping_step(it->first, p.ping, std::to_string(p.number), t);
    if (t - p.last_ms > config_.peer_idle_ms) {
      say("PEER " + std::to_string(p.number) + " out " + std::to_string(p.sock.port()));
      steam_.close(it->first);
      it = peers_.erase(it);
    } else {
      ++it;
    }
  }
}

void Link::guest_step(std::uint64_t t) {
  if (mode_ == Mode::kHello) {
    if (t - hello_since_ > config_.hello_give_up_ms) {
      if (lobby_ == 0) way_lost("the host's game did not answer through Steam"); else fail("the host's game did not answer through Steam");
      return;
    }
    if (hello_at_ == 0 || t - hello_at_ >= config_.hello_every_ms) {
      hello_at_ = t;
      send_text(owner_, kHello, true);
    }
    return;
  }
  if (mode_ != Mode::kOpen) return;
  std::vector<SteamMessage> got;
  steam_.receive(kDataChannel, got, kReceiveBatch);
  for (const SteamMessage& m : got) {
    if (m.peer != owner_) continue;
    host_heard_ = t;
    if (game_port_ != 0) game_sock_.send_to(game_port_, m.data.data(), m.data.size());
  }
  std::uint16_t from = 0;
  for (int n = 0; n < kReceiveBatch; ++n) {
    const int size = game_sock_.receive(buf_.data(), buf_.size(), from);
    if (size == -1) break;
    if (size < 0) continue;
    if (game_port_ == 0) game_port_ = from;   // the game's client: the first to send here
    if (from != game_port_) continue;
    steam_.send(owner_, kDataChannel, buf_.data(), static_cast<std::size_t>(size), false);
  }
  link_step(t);
  ping_step(owner_, host_ping_, "host", t);
  if (host_heard_ != 0 && t - host_heard_ > config_.host_gone_ms) {
    if (lobby_ == 0) way_lost("nothing from the host through Steam for a minute"); else fail("nothing from the host through Steam for a minute");
  }
}

void Link::step() {
  if (done_) return;
  std::vector<SteamEvent> events;
  steam_.poll(events);
  for (const SteamEvent& e : events) {
    on_event(e);
    if (done_) return;
  }
  std::vector<SteamMessage> control;
  steam_.receive(kControlChannel, control, kReceiveBatch);
  for (const SteamMessage& m : control) {
    on_control(m.peer, std::string(m.data.begin(), m.data.end()));
    if (done_) return;
  }
  const std::uint64_t t = now();
  if (mode_ == Mode::kListing && t >= list_until_) {
    list_end();   // (the lobbies that did not answer are not said)
  } else if (mode_ == Mode::kHosting) {
    host_step(t);
  } else if (mode_ == Mode::kHello || mode_ == Mode::kOpen) {
    guest_step(t);
  } else if (mode_ == Mode::kMet) {
    link_step(t);   // (LINK: guest links with no host way)
  }
}

// Guest links (design-steam-relay-0144 phase 5): the game's frames on the link port go to the member its OPEN
// named, on channel 2; channel 2 from a member goes to the game only under a link that names that member. No address
// is ever seen or said: Steam's relays carry it (ICE off), the game knows the member id the server offered.
void Link::close_link_session(SteamId member) {
  for (const auto& [number, m] : links_) {
    if (m == member) return;   // (another link still uses it)
  }
  if (member != owner_) steam_.close(member);
}

void Link::link_frame(const std::uint8_t* data, std::size_t size, std::uint64_t t) {
  if (size < 3) return;
  const std::uint16_t number = static_cast<std::uint16_t>(data[1] | (data[2] << 8));
  if (number == 0) return;
  if (data[0] == kFrameOpen && size >= 11) {
    SteamId member = 0;
    for (int i = 0; i < 8; ++i) member |= static_cast<SteamId>(data[3 + i]) << (8 * i);
    if (member == 0 || member == owner_ || member == steam_.self()) {
      log("a guest link to the host or to this game was not opened");
      return;
    }
    links_[number] = member;
    if (link_pending_.erase(member) != 0) steam_.accept(member);
    log("guest link " + std::to_string(number) + " open");
  } else if (data[0] == kFrameData) {
    const auto it = links_.find(number);
    if (it == links_.end()) return;
    std::vector<std::uint8_t> out(data + 1, data + size);   // [u16 link][sealed message]
    steam_.send(it->second, kLinkChannel, out.data(), out.size(), false);
  } else if (data[0] == kFrameClose) {
    const auto it = links_.find(number);
    if (it == links_.end()) return;
    const SteamId member = it->second;
    links_.erase(it);
    close_link_session(member);
    log("guest link " + std::to_string(number) + " closed");
  }
  (void)t;
}

void Link::link_step(std::uint64_t t) {
  for (auto it = link_pending_.begin(); it != link_pending_.end();) {
    it = t > it->second ? link_pending_.erase(it) : std::next(it);
  }
  if (!link_sock_.is_open()) return;
  std::uint16_t from = 0;
  for (int n = 0; n < kReceiveBatch; ++n) {
    const int size = link_sock_.receive(buf_.data(), buf_.size(), from);
    if (size == -1) break;
    if (size < 0) continue;
    if (link_game_port_ == 0) link_game_port_ = from;   // the game's link socket: the first to send here
    if (from != link_game_port_) continue;
    link_frame(buf_.data(), static_cast<std::size_t>(size), t);
  }
  std::vector<SteamMessage> got;
  steam_.receive(kLinkChannel, got, kReceiveBatch);
  for (const SteamMessage& m : got) {
    if (m.data.size() < 2 || link_game_port_ == 0) continue;
    const std::uint16_t number = static_cast<std::uint16_t>(m.data[0] | (m.data[1] << 8));
    const auto it = links_.find(number);
    if (it == links_.end() || it->second != m.peer) continue;   // only the member that link names
    std::vector<std::uint8_t> out;
    out.reserve(m.data.size() + 1);
    out.push_back(kFrameData);
    out.insert(out.end(), m.data.begin(), m.data.end());
    link_sock_.send_to(link_game_port_, out.data(), out.size());
  }
}

std::vector<const Udp*> Link::sockets() const {
  std::vector<const Udp*> out;
  if (game_sock_.is_open()) out.push_back(&game_sock_);
  if (link_sock_.is_open()) out.push_back(&link_sock_);
  for (const auto& [id, p] : peers_) out.push_back(&p.sock);
  return out;
}

}  // namespace sqsl
