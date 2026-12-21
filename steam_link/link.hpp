// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
// The tunnel. Host side: each Steam peer that is in this host's lobby and said HELLO gets its own 127.0.0.1 socket
// toward the host's co-op server, so to the server every Steam player is a separate player at 127.0.0.1. Guest side:
// one 127.0.0.1 port the game's client connects to; its datagrams go to the lobby's owner and back.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "steam_port.hpp"
#include "udp.hpp"

namespace sqsl {

constexpr int kDataChannel = 0;
constexpr int kControlChannel = 1;
// Steam guest links (design-steam-relay-0144 phase 5): guest to guest, only to members the game's OPEN named.
constexpr int kLinkChannel = 2;
// The game's frames on the link port: [u8 kind][u16 link, little-endian] then OPEN: u64 member | DATA | CLOSE.
constexpr std::uint8_t kFrameOpen = 1, kFrameData = 2, kFrameClose = 3;
constexpr const char* kHello = "HELLO squadala 1";
constexpr const char* kWelcome = "WELCOME squadala 1";
constexpr const char* kLobbyTag = "squadala_coop";   // lobby data "1": ours (App 480's lobbies are shared)

struct LinkConfig {
  std::function<void(const std::string&)> say;   // a control line for the game (without "SQSL 1 ")
  std::function<void(const std::string&)> log;   // the helper's own log
  std::function<std::uint64_t()> now_ms;
  std::size_t max_peers = 32;
  std::uint16_t guest_port = 0;   // the game's 127.0.0.1 port when joining (0: any free one)
  std::uint64_t hello_every_ms = 1000;
  std::uint64_t hello_give_up_ms = 20000;
  std::uint64_t host_gone_ms = 60000;
  std::uint64_t peer_idle_ms = 60000;
  std::uint64_t pending_ms = 10000;   // a session asked before its lobby entry showed up: rechecked this long
  std::uint64_t ping_every_ms = 2000;
  std::uint64_t ping_say_ms = 30000;
  std::uint64_t list_wait_ms = 5000;   // FRIENDS: how long the friends' lobbies may take to answer
  std::uint64_t refused_close_ms = 2000;   // Steam friends only: a refused player's session is closed this long after NOTFRIEND
};

class Link {
 public:
  Link(SteamPort& steam, LinkConfig config);
  ~Link();
  Link(const Link&) = delete;
  Link& operator=(const Link&) = delete;

  // A control line from the game, without "SQSL 1 ": HOST, JOIN, FRIENDS, QUIT; Steam ways
  // (design-direct-connection-0144): MEET and DIAL on a guest, EXPECT and FORGET on the host.
  void command(const std::string& line);
  // One round: Steam's events, both ways of every tunnel, timers.
  void step();
  std::vector<const Udp*> sockets() const;
  bool done() const { return done_; }
  bool hosting() const { return mode_ == Mode::kHosting; }
  bool open() const { return mode_ == Mode::kOpen; }
  bool listing() const { return mode_ == Mode::kListing; }
  bool met() const { return mode_ == Mode::kMet; }
  std::size_t expected() const { return expected_.size(); }
  std::size_t peers() const { return peers_.size(); }
  std::uint16_t guest_port() const { return game_sock_.port(); }
  std::uint16_t link_port() const { return link_sock_.port(); }
  std::size_t links() const { return links_.size(); }
  SteamId lobby() const { return lobby_; }

 private:
  // kListing: FRIENDS asked; back to kIdle once every friend's lobby answered (or list_wait_ms passed).
  // kMet: MEET said (a guest that joined another way, no lobby): waits for DIAL, and comes back here when that way ends.
  // After LINK (no host to dial, Addendum 0151) it carries guest links from here too.
  enum class Mode { kIdle, kCreating, kHosting, kEntering, kHello, kOpen, kListing, kMet };
  struct Ping {
    std::uint64_t sent_at = 0;    // the PING waiting for its PONG (0: none)
    std::uint64_t last_sent = 0, said_at = 0, total_ms = 0, count = 0, serial = 0;
  };
  struct Peer {
    Udp sock;
    std::uint64_t last_ms = 0;
    int number = 0;
    Ping ping;
  };

  void host(const std::vector<std::string>& words);
  void join(const std::vector<std::string>& words);
  void quit(const std::string& why);
  void friends();
  void meet(const std::vector<std::string>& words);
  void dial(const std::vector<std::string>& words);
  void link_ask();
  void expect(const std::vector<std::string>& words, bool on);
  void way_lost(const std::string& why);
  bool may_call(SteamId peer) const;
  void list_answer(SteamId lobby, bool ok);
  void list_end();
  void fail(const std::string& why);
  void on_event(const SteamEvent& e);
  void on_control(SteamId peer, const std::string& text);
  void host_step(std::uint64_t now);
  void guest_step(std::uint64_t now);
  void ping_step(SteamId peer, Ping& ping, const std::string& who, std::uint64_t now);
  void link_step(std::uint64_t now);
  void link_frame(const std::uint8_t* data, std::size_t size, std::uint64_t now);
  void close_link_session(SteamId member);
  static void pong(Ping& ping, const std::string& text, std::uint64_t now);
  void send_text(SteamId peer, const std::string& text, bool reliable);
  void say(const std::string& line) const;
  void log(const std::string& line) const;
  std::uint64_t now() const;

  SteamPort& steam_;
  LinkConfig config_;
  Mode mode_ = Mode::kIdle;
  bool done_ = false;
  SteamId lobby_ = 0;
  // Host
  std::uint16_t server_port_ = 0;
  LobbyType lobby_type_ = LobbyType::kFriends;
  std::string proto_, host_name_;
  std::string host_room_;   // HOST's room (design-lobby-sections-0144): a public game's, said in its lobby data
  // design-lobby-sections-0144 phase 2: HOST friendsonly: a HELLO is let in only from this host's own Steam friends;
  // the others are told NOTFRIEND and their session is closed at the time kept here.
  bool friends_only_ = false;
  std::map<SteamId, std::uint64_t> refused_;
  std::map<SteamId, Peer> peers_;
  std::map<SteamId, std::uint64_t> pending_;   // session asked, not (yet) a lobby member: until when to recheck
  std::set<SteamId> expected_;   // Steam ways: members the game said EXPECT (they call without being in the lobby)
  int next_number_ = 1;
  // Guest
  SteamId owner_ = 0;
  std::string want_proto_;
  Udp game_sock_;
  std::uint16_t game_port_ = 0;   // the game's client, once it sent
  std::uint64_t hello_since_ = 0, hello_at_ = 0, host_heard_ = 0;
  Ping host_ping_;
  // Guest links: the game's link port socket and its sender, the open links (link number -> member), and Steam
  // sessions other members asked for before the game's OPEN named them (until when to wait).
  Udp link_sock_;
  std::uint16_t link_game_port_ = 0;
  std::map<std::uint16_t, SteamId> links_;
  std::map<SteamId, std::uint64_t> link_pending_;
  std::vector<std::uint8_t> buf_;
  // Steam friends (phase 2): the friends' lobbies still to answer (lobby -> the friend's Steam name), until when.
  // design-lobby-sections-0144: per lobby, my friends seen in it (id -> Steam name): it is said only when its owner is one.
  std::map<SteamId, std::map<SteamId, std::string>> list_wait_;
  std::uint64_t list_until_ = 0;
  int listed_ = 0;
};

std::vector<std::string> split_words(const std::string& line);

}  // namespace sqsl
