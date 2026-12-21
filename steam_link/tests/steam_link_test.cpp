// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
// The tunnel with a fake Steam: lobbies, sessions and messages in memory; the game's sockets are real 127.0.0.1.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <algorithm>
#include <cctype>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "code.hpp"
#include "find_dll.hpp"
#include "link.hpp"
#include "udp_steam.hpp"

using namespace sqsl;

namespace {

struct Hub {
  struct Lobby {
    SteamId owner = 0;
    LobbyType type = LobbyType::kPrivate;   // (as asked of CreateLobby)
    std::set<SteamId> members;
    std::map<std::string, std::string> data;
  };
  struct Packet {
    SteamId from;
    int channel;
    std::vector<std::uint8_t> data;
  };
  std::map<SteamId, Lobby> lobbies;
  std::map<SteamId, std::deque<Packet>> inbox;
  std::map<SteamId, std::deque<SteamEvent>> events;
  SteamId next_lobby = 0x0186000000001234ull;
  bool drop_all = false;
};

class FakeSteam : public SteamPort {
 public:
  FakeSteam(Hub& hub, SteamId id) : hub_(hub), id_(id) {}
  SteamId self() override { return id_; }
  void poll(std::vector<SteamEvent>& out) override {
    auto& q = hub_.events[id_];
    while (!q.empty()) {
      out.push_back(q.front());
      q.pop_front();
    }
  }
  bool send(SteamId peer, int channel, const void* data, std::size_t size, bool) override {
    talked_.insert(peer);   // (sending opens the session from this side)
    if (hub_.drop_all) return true;
    const auto* d = static_cast<const std::uint8_t*>(data);
    hub_.inbox[peer].push_back({id_, channel, std::vector<std::uint8_t>(d, d + size)});
    return true;
  }
  void receive(int channel, std::vector<SteamMessage>& out, int max) override {
    auto& q = hub_.inbox[id_];
    for (auto it = q.begin(); it != q.end() && static_cast<int>(out.size()) < max;) {
      if (it->channel != channel) {
        ++it;
        continue;
      }
      if (!talked_.count(it->from) && !accepted_.count(it->from)) {
        if (asked_.insert(it->from).second) {
          hub_.events[id_].push_back({SteamEvent::Kind::kSessionRequest, true, it->from});
        }
        ++it;   // held until accepted
        continue;
      }
      out.push_back({it->from, it->data});
      it = q.erase(it);
    }
  }
  void accept(SteamId peer) override { accepted_.insert(peer); }
  void close(SteamId peer) override {
    accepted_.erase(peer);
    talked_.erase(peer);
    asked_.erase(peer);
  }
  void create_lobby(LobbyType type, int) override {
    const SteamId id = hub_.next_lobby++;
    hub_.lobbies[id].type = type;
    hub_.lobbies[id].owner = id_;
    hub_.lobbies[id].members.insert(id_);
    hub_.events[id_].push_back({SteamEvent::Kind::kLobbyCreated, true, id});
  }
  void join_lobby(SteamId lobby) override {
    auto it = hub_.lobbies.find(lobby);
    if (it != hub_.lobbies.end()) it->second.members.insert(id_);
    hub_.events[id_].push_back({SteamEvent::Kind::kLobbyEntered, it != hub_.lobbies.end(), lobby});
  }
  void leave_lobby(SteamId lobby) override {
    auto it = hub_.lobbies.find(lobby);
    if (it != hub_.lobbies.end()) it->second.members.erase(id_);
  }
  bool set_lobby_data(SteamId lobby, const std::string& k, const std::string& v) override {
    hub_.lobbies[lobby].data[k] = v;
    return true;
  }
  std::string lobby_data(SteamId lobby, const std::string& k) override {
    auto it = hub_.lobbies.find(lobby);
    if (it == hub_.lobbies.end()) return {};
    auto d = it->second.data.find(k);
    return d == it->second.data.end() ? std::string() : d->second;
  }
  SteamId lobby_owner(SteamId lobby) override {
    auto it = hub_.lobbies.find(lobby);
    return it == hub_.lobbies.end() ? 0 : it->second.owner;
  }
  bool lobby_member(SteamId lobby, SteamId who) override {
    auto it = hub_.lobbies.find(lobby);
    return it != hub_.lobbies.end() && it->second.members.count(who) > 0;
  }
  void set_status(const std::string& t) override { status = t; }
  void clear_status() override { status.clear(); }
  std::vector<FriendInLobby> friends_in_lobbies() override { return friends; }
  bool can_check_friends() override { return friend_calls; }
  bool is_friend(SteamId who) override { return friend_calls && my_friends.count(who) > 0; }
  bool request_lobby_data(SteamId lobby) override {
    if (!answer_data) return true;   // (asked; Steam never answers)
    hub_.events[id_].push_back({SteamEvent::Kind::kLobbyData, hub_.lobbies.count(lobby) > 0, lobby});
    return true;
  }
  std::string status;
  std::vector<FriendInLobby> friends;
  bool answer_data = true;
  std::set<SteamId> my_friends;   // (is_friend: this player's immediate Steam friends)
  bool friend_calls = true;       // (false: a Steam library without the friends-list calls)
  bool closed(SteamId peer) const { return !talked_.count(peer) && !accepted_.count(peer); }

 private:
  Hub& hub_;
  SteamId id_;
  std::set<SteamId> talked_, accepted_, asked_;
};

struct Side {
  std::vector<std::string> said;
  std::uint64_t clock = 1000;
  LinkConfig config() {
    LinkConfig c;
    c.say = [this](const std::string& s) { said.push_back(s); };
    c.now_ms = [this] { return clock; };
    return c;
  }
  std::string last(const std::string& head) const {
    for (auto it = said.rbegin(); it != said.rend(); ++it) {
      if (it->rfind(head, 0) == 0) return *it;
    }
    return {};
  }
};

void run(std::vector<Link*> links, int rounds, std::vector<Side*> sides = {}) {
  for (int i = 0; i < rounds; ++i) {
    for (Side* s : sides) s->clock += 10;
    for (Link* l : links) l->step();
  }
}

std::string word(const std::string& line, int n) {
  const auto w = split_words(line);
  return n < static_cast<int>(w.size()) ? w[static_cast<std::size_t>(n)] : std::string();
}

}  // namespace

TEST_CASE("steam_link: a Steam code reads back as its lobby, typed loosely") {
  const std::uint64_t lobby = 0x0186000000ABCDEFull;
  const std::string code = steam_code(lobby);
  CHECK(code.size() == 15);
  CHECK(code.rfind("S-", 0) == 0);
  CHECK(parse_steam_code(code) == lobby);
  std::string lower = code;
  for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  CHECK(parse_steam_code(lower) == lobby);
  CHECK(parse_steam_code("  " + code.substr(0, 7) + "-" + code.substr(7) + " ") == lobby);
  CHECK(parse_steam_code(std::string("S-") + "0O1IL" + code.substr(7)) == parse_steam_code("S-00111" + code.substr(7)));
  CHECK_FALSE(parse_steam_code("S-123"));
  CHECK_FALSE(parse_steam_code(code.substr(2)));   // no S-
  CHECK_FALSE(parse_steam_code("S-ZZZZZZZZZZZZZ"));   // more than 64 bits
  CHECK_FALSE(parse_steam_code("S-000000000000U"));   // U is no symbol
  CHECK(looks_like_steam_code("s-x"));
  CHECK_FALSE(looks_like_steam_code("ABCD@relay"));
}

TEST_CASE("steam_link: library folders come from libraryfolders.vdf") {
  const std::string vdf =
      "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n\t}\n"
      "\t\"1\"\n\t{\n\t\t\"path\"\t\t\"D:\\\\Games\"\n\t}\n}\n";
  const auto f = library_folders_from_vdf(vdf);
  REQUIRE(f.size() == 2);
  CHECK(f[0] == "C:\\Program Files (x86)\\Steam");
  CHECK(f[1] == "D:\\Games");
  CHECK_FALSE(steam_library_candidates().empty());
}

TEST_CASE("steam_link: a library path outside the ANSI code page survives (a Chinese user folder)") {
  const std::string folder = "C:/\xE7\x8E\xA9\xE5\xAE\xB6/Steam";   // UTF-8 for a two-character Chinese name
  const auto p = path_from_utf8(folder) / "steam_api64.dll";
  CHECK(utf8_of(p.parent_path()) == folder);
  CHECK(utf8_of(p.filename()) == "steam_api64.dll");
  const auto f = library_folders_from_vdf("\t\"path\"\t\t\"" + folder + "\"\n");
  REQUIRE(f.size() == 1);
  CHECK(utf8_of(path_from_utf8(f[0])) == folder);
}

TEST_CASE("steam_link: a guest plays through the host's lobby, and the server sees it at 127.0.0.1") {
  std::string why;
  REQUIRE(net_start(why));
  Hub hub;
  FakeSteam host_steam(hub, 100), guest_steam(hub, 200);
  Side hs, gs;
  Link host(host_steam, hs.config());
  Link guest(guest_steam, gs.config());
  Udp server;
  REQUIRE(server.open(0, why));
  host.command("HOST " + std::to_string(server.port()) + " friends 27 - dauro");
  run({&host}, 2);
  const std::string ready = hs.last("READY ");
  REQUIRE_FALSE(ready.empty());
  CHECK(host.hosting());
  CHECK(hub.lobbies[host.lobby()].data["squadala_coop"] == "1");
  CHECK(hub.lobbies[host.lobby()].data["proto"] == "27");
  CHECK(hub.lobbies[host.lobby()].data.count("password") == 0);
  CHECK(host_steam.status == "Squadala co-op: hosting");

  guest.command("JOIN " + word(ready, 1) + " 27");
  run({&guest, &host}, 10);
  const std::string open = gs.last("OPEN ");
  REQUIRE_FALSE(open.empty());
  // "PEER 1 in <host's port for it> <member>" (the server tells Steam guests apart by the port).
  const std::string peer_in = hs.last("PEER ");
  CHECK(word(peer_in, 2) == "in");
  CHECK(word(peer_in, 4) == "200");
  const auto port = static_cast<std::uint16_t>(std::stoi(word(open, 1)));
  CHECK(port == guest.guest_port());
  CHECK(word(open, 2) == std::to_string(guest.link_port()));   // (guest links' port)

  // The game's client sends to the helper's port; the server answers whoever sent it.
  Udp client;
  REQUIRE(client.open(0, why));
  const std::string hello = "enet-connect";
  REQUIRE(client.send_to(port, hello.data(), hello.size()));
  char buf[256];
  std::uint16_t from = 0;
  int got = -1;
  for (int i = 0; i < 200 && got < 0; ++i) {
    run({&guest, &host}, 1);
    wait_readable({&server}, 2);
    got = server.receive(buf, sizeof buf, from);
  }
  REQUIRE(got == static_cast<int>(hello.size()));
  CHECK(std::string(buf, static_cast<std::size_t>(got)) == hello);
  CHECK(from != port);   // the host's own socket for this guest, not the guest's
  CHECK(word(peer_in, 3) == std::to_string(from));   // the port PEER named is the one the server sees
  const std::string answer = "enet-verify";
  REQUIRE(server.send_to(from, answer.data(), answer.size()));
  got = -1;
  for (int i = 0; i < 200 && got < 0; ++i) {
    run({&host, &guest}, 1);
    wait_readable({&client}, 2);
    got = client.receive(buf, sizeof buf, from);
  }
  REQUIRE(got == static_cast<int>(answer.size()));
  CHECK(std::string(buf, static_cast<std::size_t>(got)) == answer);
  CHECK(from == port);

  // Pings: each side says its round trip every 30 s.
  run({&host, &guest}, 3200, {&hs, &gs});
  CHECK_FALSE(gs.last("PING host ").empty());
  CHECK_FALSE(hs.last("PING 1 ").empty());

  guest.command("QUIT");
  CHECK(guest.done());
  run({&host}, 2);
  CHECK(hs.last("PEER ") == "PEER 1 out " + word(peer_in, 3));
  CHECK(host.peers() == 0);
}

namespace {
// A game's link socket: sends frames to the helper's link port, reads what the helper hands it.
struct LinkGame {
  Udp sock;
  std::uint16_t helper = 0;
  void frame(std::uint8_t kind, std::uint16_t link, const std::vector<std::uint8_t>& rest = {}) {
    std::vector<std::uint8_t> f{kind, static_cast<std::uint8_t>(link & 0xff), static_cast<std::uint8_t>(link >> 8)};
    f.insert(f.end(), rest.begin(), rest.end());
    sock.send_to(helper, f.data(), f.size());
  }
  void open(std::uint16_t link, SteamId member) {
    std::vector<std::uint8_t> m;
    for (int i = 0; i < 8; ++i) m.push_back(static_cast<std::uint8_t>(member >> (8 * i)));
    frame(kFrameOpen, link, m);
  }
  std::vector<std::vector<std::uint8_t>> got(std::vector<Link*> links, int rounds) {
    std::vector<std::vector<std::uint8_t>> out;
    std::uint8_t buf[512];
    std::uint16_t from = 0;
    for (int i = 0; i < rounds; ++i) {
      run(links, 1);
      for (;;) {
        const int n = sock.receive(buf, sizeof buf, from);
        if (n == -1) break;
        if (n >= 0 && from == helper) out.emplace_back(buf, buf + n);
      }
    }
    return out;
  }
};
}  // namespace

TEST_CASE("steam_link: guest links carry a game's frames to the member its OPEN names, and nobody else's") {
  std::string why;
  REQUIRE(net_start(why));
  Hub hub;
  FakeSteam host_steam(hub, 100), a_steam(hub, 200), b_steam(hub, 300), stranger_steam(hub, 400);
  Side hs, as, bs;
  Link host(host_steam, hs.config());
  Link a(a_steam, as.config());
  Link b(b_steam, bs.config());
  Udp server;
  REQUIRE(server.open(0, why));
  host.command("HOST " + std::to_string(server.port()) + " friends 27 -");
  run({&host}, 2);
  a.command("JOIN " + word(hs.last("READY "), 1) + " 27");
  b.command("JOIN " + word(hs.last("READY "), 1) + " 27");
  run({&a, &b, &host}, 10);
  REQUIRE(a.open());
  REQUIRE(b.open());
  LinkGame ga, gb;
  REQUIRE(ga.sock.open(0, why));
  REQUIRE(gb.sock.open(0, why));
  ga.helper = static_cast<std::uint16_t>(std::stoi(word(as.last("OPEN "), 2)));
  gb.helper = static_cast<std::uint16_t>(std::stoi(word(bs.last("OPEN "), 2)));

  // Not opened: an OPEN naming the host or no one. (Someone outside the lobby is opened: the server named it, and
  // guests that joined by invite code or room share no lobby; design-direct-connection-0144.)
  ga.open(5, 100);
  ga.open(7, 0);
  ga.got({&a}, 3);
  CHECK(a.links() == 0);

  // The server offered link 9 to both; each game opens it to the other's member.
  ga.open(9, 300);
  gb.open(9, 200);
  ga.got({&a, &b}, 3);
  CHECK(a.links() == 1);
  CHECK(b.links() == 1);
  ga.frame(kFrameData, 9, {'h', 'i'});
  auto at_b = gb.got({&a, &b}, 10);
  REQUIRE(at_b.size() == 1);
  CHECK(at_b[0] == std::vector<std::uint8_t>{kFrameData, 9, 0, 'h', 'i'});
  gb.frame(kFrameData, 9, {'y', 'o'});
  auto at_a = ga.got({&a, &b}, 10);
  REQUIRE(at_a.size() == 1);
  CHECK(at_a[0] == std::vector<std::uint8_t>{kFrameData, 9, 0, 'y', 'o'});
  // Nothing of it reached the host's server: guest links never go by the host.
  char buf[64];
  std::uint16_t from = 0;
  CHECK(server.receive(buf, sizeof buf, from) == -1);

  // A stranger (not in the lobby), or a member under a link that is not its own, gets nothing to the game.
  const std::vector<std::uint8_t> fake{9, 0, 'x'};
  stranger_steam.send(200, kLinkChannel, fake.data(), fake.size(), false);
  host_steam.send(200, kLinkChannel, fake.data(), fake.size(), false);
  const std::vector<std::uint8_t> other_link{8, 0, 'x'};
  b_steam.send(200, kLinkChannel, other_link.data(), other_link.size(), false);
  CHECK(ga.got({&a}, 5).empty());

  // CLOSE: the link is gone; B's frames under it no longer reach A's game.
  ga.frame(kFrameClose, 9);
  ga.got({&a}, 2);
  CHECK(a.links() == 0);
  gb.frame(kFrameData, 9, {'z'});
  gb.got({&a, &b}, 3);
  CHECK(ga.got({&a, &b}, 5).empty());
}

TEST_CASE("steam_link: Steam ways: MEET says the guest's id, DIAL reaches only a host that EXPECTs it, FORGET ends it") {
  std::string why;
  REQUIRE(net_start(why));
  Hub hub;
  FakeSteam host_steam(hub, 100), guest_steam(hub, 200), stranger_steam(hub, 300);
  Side hs, gs, ss;
  Link host(host_steam, hs.config());
  Link guest(guest_steam, gs.config());
  Link stranger(stranger_steam, ss.config());
  Udp server;
  REQUIRE(server.open(0, why));
  host.command("HOST " + std::to_string(server.port()) + " friends 27 -");
  run({&host}, 2);
  CHECK(hs.last("ME ") == "ME 100");   // (the host's server hands it to guests, sealed)

  guest.command("MEET 27");
  CHECK(guest.met());
  CHECK(gs.last("ME ") == "ME 200");
  CHECK(hub.lobbies[host.lobby()].members.count(200) == 0);   // no lobby entered
  guest.command("DIAL 200");   // its own id: nothing
  CHECK(guest.met());

  // Not expected yet: HELLO gets nothing; after the give-up time the way is lost, the guest waits again.
  guest.command("DIAL 100");
  run({&guest, &host}, 10, {&gs, &hs});
  CHECK(host.peers() == 0);
  CHECK(gs.last("OPEN ").empty());
  gs.clock += 21000;
  run({&guest, &host}, 2);
  CHECK(guest.met());
  CHECK(gs.last("NO WAY ") == "NO WAY the host's game did not answer through Steam");
  CHECK_FALSE(guest.done());

  // EXPECT: the same guest dials again and gets in, as a lobby guest does.
  host.command("EXPECT 200");
  CHECK(host.expected() == 1);
  guest.command("DIAL 100");
  run({&guest, &host}, 10);
  REQUIRE(guest.open());
  const std::string open = gs.last("OPEN ");
  REQUIRE_FALSE(open.empty());
  CHECK(word(open, 2) == std::to_string(guest.link_port()));
  const std::string peer_in = hs.last("PEER ");
  CHECK(word(peer_in, 2) == "in");
  CHECK(word(peer_in, 4) == "200");
  Udp client;
  REQUIRE(client.open(0, why));
  const std::string probe = "probe";
  REQUIRE(client.send_to(static_cast<std::uint16_t>(std::stoi(word(open, 1))), probe.data(), probe.size()));
  char buf[64];
  std::uint16_t from = 0;
  int got = -1;
  for (int i = 0; i < 200 && got < 0; ++i) {
    run({&guest, &host}, 1);
    wait_readable({&server}, 2);
    got = server.receive(buf, sizeof buf, from);
  }
  CHECK(got == static_cast<int>(probe.size()));
  CHECK(word(peer_in, 3) == std::to_string(from));

  // A member nobody expects gets no way in, even by dialling.
  stranger.command("MEET 27");
  stranger.command("DIAL 100");
  run({&stranger, &host}, 10);
  CHECK(host.peers() == 1);
  CHECK_FALSE(stranger.open());

  // FORGET (the player left the server): its tunnel ends, its helper is told and waits for a new DIAL.
  host.command("FORGET 200");
  CHECK(host.expected() == 0);
  CHECK(hs.last("PEER ") == "PEER 1 out " + word(peer_in, 3));
  CHECK(host.peers() == 0);
  run({&guest, &host}, 3);
  CHECK(guest.met());
  CHECK(gs.last("NO WAY ") == "NO WAY the host ended the Steam way");
  CHECK(guest.guest_port() == 0);
}

TEST_CASE("steam_link: two guests that joined without a lobby link up by the members their OPENs name") {
  std::string why;
  REQUIRE(net_start(why));
  Hub hub;
  FakeSteam host_steam(hub, 100), a_steam(hub, 200), b_steam(hub, 300);
  Side hs, as, bs;
  Link host(host_steam, hs.config());
  Link a(a_steam, as.config());
  Link b(b_steam, bs.config());
  Udp server;
  REQUIRE(server.open(0, why));
  host.command("HOST " + std::to_string(server.port()) + " friends 27 -");
  run({&host}, 2);
  host.command("EXPECT 200");
  host.command("EXPECT 300");
  a.command("MEET 27");
  b.command("MEET 27");
  a.command("DIAL 100");
  b.command("DIAL 100");
  run({&a, &b, &host}, 10);
  REQUIRE(a.open());
  REQUIRE(b.open());
  LinkGame ga, gb;
  REQUIRE(ga.sock.open(0, why));
  REQUIRE(gb.sock.open(0, why));
  ga.helper = static_cast<std::uint16_t>(std::stoi(word(as.last("OPEN "), 2)));
  gb.helper = static_cast<std::uint16_t>(std::stoi(word(bs.last("OPEN "), 2)));
  ga.open(4, 300);
  gb.open(4, 200);
  ga.got({&a, &b}, 3);
  ga.frame(kFrameData, 4, {'h', 'i'});
  auto at_b = gb.got({&a, &b}, 10);
  REQUIRE(at_b.size() == 1);
  CHECK(at_b[0] == std::vector<std::uint8_t>{kFrameData, 4, 0, 'h', 'i'});
}

TEST_CASE("steam_link: LINK (Addendum 0151): two guests with no host to dial link up, only after MEET, one port with a later OPEN") {
  std::string why;
  REQUIRE(net_start(why));
  Hub hub;
  FakeSteam a_steam(hub, 200), b_steam(hub, 300);
  Side as, bs;
  Link a(a_steam, as.config());
  Link b(b_steam, bs.config());
  a.command("LINK");   // (before MEET: nothing)
  CHECK(as.last("LINK ").empty());
  CHECK(a.link_port() == 0);
  a.command("MEET 27");
  b.command("MEET 27");
  a.command("LINK");
  b.command("LINK");
  REQUIRE_FALSE(as.last("LINK ").empty());
  CHECK(word(as.last("LINK "), 1) == std::to_string(a.link_port()));
  CHECK(a.met());   // (no host way: still waiting for a DIAL that may never come)
  a.command("LINK");   // (asked again: the same port)
  CHECK(word(as.last("LINK "), 1) == std::to_string(a.link_port()));
  LinkGame ga, gb;
  REQUIRE(ga.sock.open(0, why));
  REQUIRE(gb.sock.open(0, why));
  ga.helper = static_cast<std::uint16_t>(std::stoi(word(as.last("LINK "), 1)));
  gb.helper = static_cast<std::uint16_t>(std::stoi(word(bs.last("LINK "), 1)));
  ga.open(6, 300);
  gb.open(6, 200);
  ga.got({&a, &b}, 3);
  CHECK(a.links() == 1);
  CHECK(b.links() == 1);
  ga.frame(kFrameData, 6, {'h', 'i'});
  auto at_b = gb.got({&a, &b}, 10);
  REQUIRE(at_b.size() == 1);
  CHECK(at_b[0] == std::vector<std::uint8_t>{kFrameData, 6, 0, 'h', 'i'});
  gb.frame(kFrameData, 6, {'y', 'o'});
  auto at_a = ga.got({&a, &b}, 10);
  REQUIRE(at_a.size() == 1);
  CHECK(at_a[0] == std::vector<std::uint8_t>{kFrameData, 6, 0, 'y', 'o'});
  // The helper ends (QUIT): the game is told BYE, the links are gone.
  a.command("QUIT");
  CHECK(a.done());
  CHECK(as.last("BYE") == "BYE");
  CHECK(a.link_port() == 0);
}

TEST_CASE("steam_link: nobody outside the lobby gets a way in") {
  std::string why;
  REQUIRE(net_start(why));
  Hub hub;
  FakeSteam host_steam(hub, 100), stranger(hub, 300);
  Side hs;
  Link host(host_steam, hs.config());
  host.command("HOST 27015 public 27 -");
  run({&host}, 2);
  REQUIRE(host.hosting());
  const std::string hello = kHello;
  stranger.send(100, kControlChannel, hello.data(), hello.size(), true);
  stranger.send(100, kDataChannel, "x", 1, false);
  run({&host}, 5);
  std::vector<SteamMessage> back;
  stranger.receive(kControlChannel, back, 8);
  CHECK(back.empty());
  CHECK(host.peers() == 0);
  hs.clock += 20000;   // the pending ask runs out
  run({&host}, 2);
  CHECK(host.peers() == 0);
}

TEST_CASE("steam_link: a lobby that is not ours, or another protocol, is refused") {
  Hub hub;
  FakeSteam other_mod(hub, 400), host_steam(hub, 100), guest_steam(hub, 200);
  other_mod.create_lobby(LobbyType::kPublic, 4);
  std::vector<SteamEvent> e;
  other_mod.poll(e);
  REQUIRE(e.size() == 1);
  {
    Side gs;
    Link guest(guest_steam, gs.config());
    guest.command("JOIN " + steam_code(e[0].id) + " 27");
    run({&guest}, 2);
    CHECK(gs.last("FAIL ").find("not a Squadala co-op game") != std::string::npos);
    CHECK(guest.done());
  }
  Side hs, gs;
  Link host(host_steam, hs.config());
  host.command("HOST 27015 friends 26 -");
  run({&host}, 2);
  Link guest(guest_steam, gs.config());
  guest.command("JOIN " + word(hs.last("READY "), 1) + " 27");
  run({&guest}, 2);
  CHECK(gs.last("FAIL ").find("protocol 26") != std::string::npos);
  Side bad;
  Link nothing(guest_steam, bad.config());
  nothing.command("JOIN ABCD@relay");
  CHECK(bad.last("FAIL ").find("not a Steam code") != std::string::npos);
}

TEST_CASE("steam_link: a host that never answers, or goes quiet, ends the guest's link with a reason") {
  std::string why;
  REQUIRE(net_start(why));
  Hub hub;
  FakeSteam host_steam(hub, 100), guest_steam(hub, 200);
  Side hs, gs;
  Link host(host_steam, hs.config());
  host.command("HOST 27015 friends 27 -");
  run({&host}, 2);
  const std::string code = word(hs.last("READY "), 1);
  {
    Side quiet;
    Link guest(guest_steam, quiet.config());
    guest.command("JOIN " + code + " 27");
    hub.drop_all = true;
    run({&guest}, 2100, {&quiet});
    CHECK(quiet.last("FAIL ").find("did not answer") != std::string::npos);
    hub.drop_all = false;
  }
  FakeSteam guest2(hub, 201);
  Link guest(guest2, gs.config());
  guest.command("JOIN " + code + " 27");
  run({&guest, &host}, 10);
  REQUIRE(guest.open());
  hub.drop_all = true;
  run({&guest}, 6100, {&gs});
  CHECK(gs.last("FAIL ").find("nothing from the host") != std::string::npos);
  CHECK(guest.done());
}

TEST_CASE("steam_link: the host's QUIT tells its guests") {
  std::string why;
  REQUIRE(net_start(why));
  Hub hub;
  FakeSteam host_steam(hub, 100), guest_steam(hub, 200);
  Side hs, gs;
  Link host(host_steam, hs.config());
  Link guest(guest_steam, gs.config());
  host.command("HOST 27015 friends 27 -");
  run({&host}, 2);
  guest.command("JOIN " + word(hs.last("READY "), 1));
  run({&guest, &host}, 10);
  REQUIRE(guest.open());
  host.command("QUIT");
  CHECK(host_steam.status.empty());
  CHECK(hub.lobbies[host.lobby()].members.count(100) == 0);
  run({&guest}, 2);
  CHECK(gs.last("FAIL ").find("ended the game") != std::string::npos);
}

TEST_CASE("steam_link: FRIENDS lists the friends hosting a co-op lobby, never another game's, and ends with a count") {
  Hub hub;
  FakeSteam host_a(hub, 11), host_b(hub, 12), other(hub, 13), me(hub, 20);
  Side sa, sb, so, si;
  Link a(host_a, sa.config()), b(host_b, sb.config()), o(other, so.config()), mine(me, si.config());
  a.command("HOST 27001 friends 27 - Saria");
  b.command("HOST 27002 friends 26 - Mido");
  a.step();
  b.step();
  REQUIRE(a.hosting());
  REQUIRE(b.hosting());
  const SteamId lobby_a = a.lobby(), lobby_b = b.lobby();
  const SteamId lobby_other = hub.next_lobby++;   // another 480 game's lobby: no squadala tag
  hub.lobbies[lobby_other].owner = 13;
  hub.lobbies[lobby_other].data["game"] = "spacewar";
  me.friends = {{11, "Saria Steam", lobby_a}, {12, "Mido\nX", lobby_b}, {13, "Stranger", lobby_other},
                {14, "Gone", 0x0186000000009999ull}};
  mine.command("FRIENDS");
  CHECK(mine.listing());
  mine.step();
  CHECK_FALSE(mine.listing());
  CHECK(si.last("FRIEND ") != "");
  int friends = 0;
  bool saw_a = false, saw_b = false;
  for (const std::string& s : si.said) {
    if (s.rfind("FRIEND ", 0) != 0) continue;
    ++friends;
    saw_a = saw_a || s == "FRIEND " + steam_code(lobby_a) + " 27 f - Saria Steam";   // (the friend's Steam name)
    saw_b = saw_b || s == "FRIEND " + steam_code(lobby_b) + " 26 f - Mido X";   // (a control character: one line)
    CHECK(s.find("Stranger") == std::string::npos);
  }
  CHECK(friends == 2);
  CHECK(saw_a);
  CHECK(saw_b);
  CHECK(si.last("FRIENDS ") == "FRIENDS 2");
  // nothing was entered: the friends' lobbies have no new member
  CHECK_FALSE(hub.lobbies[lobby_a].members.count(20));
  // asked again: the same list
  si.said.clear();
  mine.command("FRIENDS");
  mine.step();
  CHECK(si.last("FRIENDS ") == "FRIENDS 2");
  // Steam never answers: the list ends after list_wait_ms with what it has
  me.answer_data = false;
  si.said.clear();
  mine.command("FRIENDS");
  mine.step();
  CHECK(mine.listing());
  si.clock += 6000;
  mine.step();
  CHECK_FALSE(mine.listing());
  CHECK(si.last("FRIENDS ") == "FRIENDS 0");
  // no friends at all: at once
  me.friends.clear();
  si.said.clear();
  mine.command("FRIENDS");
  CHECK(si.last("FRIENDS ") == "FRIENDS 0");
  // and then the same helper still joins by code
  mine.command("JOIN " + steam_code(lobby_a) + " 27");
  mine.step();
  CHECK(hub.lobbies[lobby_a].members.count(20) == 1);
}

TEST_CASE("steam_link: FRIEND says only games a friend HOSTS, with its kind, a public game's room and the friend's Steam name") {
  Hub hub;
  FakeSteam pub(hub, 11), plain(hub, 12), me(hub, 20), guest(hub, 40);
  Side sp, sl, si, sg;
  Link p(pub, sp.config()), l(plain, sl.config()), mine(me, si.config()), g(guest, sg.config());
  p.command("HOST 27001 public 27 forest-4821 Saria");
  l.command("HOST 27002 friends 27 ignored-room Mido");   // (a friends' game: no room in its lobby)
  p.step();
  l.step();
  REQUIRE(p.hosting());
  REQUIRE(l.hosting());
  CHECK(hub.lobbies[p.lobby()].data["owner"] == "11");
  CHECK(hub.lobbies[p.lobby()].data["kind"] == "p");
  CHECK(hub.lobbies[p.lobby()].type == LobbyType::kFriends);   // (never in Steam's lobby search: its host's id stays unseen)
  CHECK(hub.lobbies[p.lobby()].data["room"] == "forest-4821");
  CHECK(hub.lobbies[l.lobby()].data["kind"] == "f");
  CHECK(hub.lobbies[l.lobby()].data.count("room") == 0);
  // by hand: a Steam-friends-only game my friend 13 hosts; a stranger's (30) game my friend 14 is a guest in; one my
  // friends 15 (host) and 16 (guest) are both in, of a kind this helper does not know
  const SteamId only = hub.next_lobby++, strangers = hub.next_lobby++, two = hub.next_lobby++;
  for (const SteamId id : {only, strangers, two}) {
    hub.lobbies[id].data = {{kLobbyTag, "1"}, {"proto", "27"}, {"kind", "o"}, {"name", "Link"}};
  }
  hub.lobbies[only].data["owner"] = "13";
  hub.lobbies[strangers].data["owner"] = "30";
  hub.lobbies[two].data["owner"] = "15";
  hub.lobbies[two].data["kind"] = "x";
  me.friends = {{11, "Saria Steam", p.lobby()}, {12, "Mido Steam", l.lobby()}, {13, "Ruto", only},
                {14, "Guest of 30", strangers}, {15, "Darunia", two}, {16, "Nabooru", two}};
  mine.command("FRIENDS");
  mine.step();
  std::vector<std::string> lines;
  for (const std::string& s : si.said) {
    if (s.rfind("FRIEND ", 0) == 0) lines.push_back(s);
  }
  std::sort(lines.begin(), lines.end());
  std::vector<std::string> want{"FRIEND " + steam_code(p.lobby()) + " 27 p forest-4821 Saria Steam",
                                "FRIEND " + steam_code(l.lobby()) + " 27 f - Mido Steam",
                                "FRIEND " + steam_code(only) + " 27 o - Ruto",
                                "FRIEND " + steam_code(two) + " 27 f - Darunia"};   // (once, by its host)
  std::sort(want.begin(), want.end());
  CHECK(lines == want);
  CHECK(si.last("FRIENDS ") == "FRIENDS 4");
  // a room that is not a room name: never said (the game then asks the password)
  hub.lobbies[p.lobby()].data["room"] = "two words";
  si.said.clear();
  mine.command("FRIENDS");
  mine.step();
  bool saw = false;
  for (const std::string& s : si.said) saw = saw || s == "FRIEND " + steam_code(p.lobby()) + " 27 p - Saria Steam";
  CHECK(saw);
  // Steam handed the lobby to someone else (its host left): JOIN says so, never a game with no host
  hub.lobbies[l.lobby()].owner = 16;
  g.command("JOIN " + steam_code(l.lobby()) + " 27");
  g.step();
  CHECK(sg.last("FAIL ").find("the host left that game") != std::string::npos);
}

TEST_CASE("steam_link: the fake Steam over UDP is only for OOT_COOP_TEST=1 with a member id") {
  std::map<std::string, std::string> env;
  const auto get = [&env](const char* name) -> const char* {
    const auto it = env.find(name);
    return it == env.end() ? nullptr : it->second.c_str();
  };
  FakeSteamConfig c;
  env["OOT_COOP_FAKE_STEAM_ID"] = "41";
  CHECK_FALSE(fake_steam_wanted(get, c));   // (no OOT_COOP_TEST: the real Steam)
  env["OOT_COOP_TEST"] = "0";
  CHECK_FALSE(fake_steam_wanted(get, c));
  env["OOT_COOP_TEST"] = "1";
  REQUIRE(fake_steam_wanted(get, c));
  CHECK(c.id == 41);
  CHECK(c.base_port == 47000);
  CHECK(c.delay_ms == 0);
  env["OOT_COOP_FAKE_STEAM_BASE"] = "46100";
  env["OOT_COOP_FAKE_STEAM_DELAY_MS"] = "40";
  REQUIRE(fake_steam_wanted(get, c));
  CHECK(c.base_port == 46100);
  CHECK(c.delay_ms == 40);
  env["OOT_COOP_FAKE_STEAM_ID"] = "0";
  CHECK_FALSE(fake_steam_wanted(get, c));
  env["OOT_COOP_FAKE_STEAM_ID"] = "x";
  CHECK_FALSE(fake_steam_wanted(get, c));
}

TEST_CASE("steam_link: the fake Steam holds a stranger's first message until accepted, after its delay") {
  std::string why;
  REQUIRE(net_start(why));
  std::uint64_t clock = 1000;
  FakeSteamConfig ca{31, 46150, 40, [&clock] { return clock; }};
  FakeSteamConfig cb{32, 46150, 40, [&clock] { return clock; }};
  UdpSteam a(ca), b(cb);
  REQUIRE(a.open(why));
  REQUIRE(b.open(why));
  REQUIRE(a.send(32, kControlChannel, "hi", 2, true));
  wait_readable({&b.socket()}, 50);
  std::vector<SteamEvent> events;
  b.poll(events);
  CHECK(events.empty());   // (not yet: 40 ms to go)
  clock += 40;
  b.poll(events);
  REQUIRE(events.size() == 1);
  CHECK(events[0].kind == SteamEvent::Kind::kSessionRequest);
  CHECK(events[0].id == 31);
  std::vector<SteamMessage> got;
  b.receive(kControlChannel, got, 8);
  CHECK(got.empty());   // held until accepted
  b.accept(31);
  b.receive(kControlChannel, got, 8);
  REQUIRE(got.size() == 1);
  CHECK(std::string(got[0].data.begin(), got[0].data.end()) == "hi");
  REQUIRE(b.send(31, kControlChannel, "yo", 2, true));
  wait_readable({&a.socket()}, 50);
  got.clear();
  a.receive(kControlChannel, got, 8);   // (read in: it waits its 40 ms)
  CHECK(got.empty());
  clock += 40;
  a.receive(kControlChannel, got, 8);
  REQUIRE(got.size() == 1);   // a spoke first: no ask
  CHECK(got[0].peer == 32);
}

TEST_CASE("steam_link: two helpers on the fake Steam meet by MEET, EXPECT and DIAL, no lobby") {
  std::string why;
  REQUIRE(net_start(why));
  UdpSteam host_steam(FakeSteamConfig{41, 46200, 0, {}}), guest_steam(FakeSteamConfig{42, 46200, 0, {}});
  REQUIRE(host_steam.open(why));
  REQUIRE(guest_steam.open(why));
  Side hs, gs;
  Link host(host_steam, hs.config());
  Link guest(guest_steam, gs.config());
  Udp server;
  REQUIRE(server.open(0, why));
  host.command("HOST " + std::to_string(server.port()) + " friends 27 -");
  for (int i = 0; i < 20 && hs.last("ME ").empty(); ++i) run({&host}, 1);
  CHECK(hs.last("ME ") == "ME 41");
  host.command("EXPECT 42");
  guest.command("MEET 27");
  CHECK(gs.last("ME ") == "ME 42");
  guest.command("DIAL 41");
  for (int i = 0; i < 500 && !guest.open(); ++i) {
    wait_readable({&host_steam.socket(), &guest_steam.socket()}, 2);
    run({&guest, &host}, 1);
  }
  REQUIRE(guest.open());
  CHECK(host.peers() == 1);
  CHECK(word(hs.last("PEER "), 4) == "42");
}

TEST_CASE("steam_link: Steam friends only lets in the host's Steam friends, another member is told NOTFRIEND, no PEER") {
  std::string why;
  REQUIRE(net_start(why));
  Hub hub;
  FakeSteam host_steam(hub, 100), friend_steam(hub, 200), stranger_steam(hub, 300);
  host_steam.my_friends = {200};
  Side hs, fs, ss;
  Link host(host_steam, hs.config());
  Link pal(friend_steam, fs.config());
  Link stranger(stranger_steam, ss.config());
  Udp server;
  REQUIRE(server.open(0, why));
  host.command("HOST " + std::to_string(server.port()) + " friendsonly 27 - dauro");
  run({&host}, 2, {&hs});
  const std::string ready = hs.last("READY ");
  REQUIRE_FALSE(ready.empty());
  CHECK(hub.lobbies[host.lobby()].data["kind"] == "o");
  CHECK(hub.lobbies[host.lobby()].data.count("room") == 0);

  pal.command("JOIN " + word(ready, 1) + " 27");
  run({&pal, &host}, 10, {&hs, &fs});
  CHECK_FALSE(fs.last("OPEN ").empty());
  CHECK(word(hs.last("PEER "), 4) == "200");
  CHECK(host.peers() == 1);

  stranger.command("JOIN " + word(ready, 1) + " 27");
  run({&stranger, &host}, 10, {&hs, &ss});
  CHECK(ss.last("OPEN ").empty());
  CHECK(ss.last("FAIL ") == "FAIL this game lets in only its host's Steam friends");
  CHECK(stranger.done());
  CHECK(host.peers() == 1);   // (no socket for it)
  for (const std::string& line : hs.said) CHECK(word(line, 4) != "300");   // (no PEER line names it)
  run({&host}, 250, {&hs});   // (2.5 s: its session is closed)
  CHECK(host_steam.closed(300));
  CHECK(host.hosting());
  CHECK(host.peers() == 1);
}

TEST_CASE("steam_link: Steam friends only without Steam's friends-list calls fails, never an open lobby") {
  Hub hub;
  FakeSteam host_steam(hub, 100);
  host_steam.friend_calls = false;
  Side hs;
  Link host(host_steam, hs.config());
  host.command("HOST 27510 friendsonly 27 - dauro");
  run({&host}, 2, {&hs});
  CHECK(hs.last("FAIL ") == "FAIL Steam friends only needs a newer Steam");
  CHECK(hs.last("READY ").empty());
  CHECK(hub.lobbies.empty());
  CHECK(host.done());
}

TEST_CASE("steam_link: a plain friends' game lets in any member, friend or not") {
  std::string why;
  REQUIRE(net_start(why));
  Hub hub;
  FakeSteam host_steam(hub, 100), guest_steam(hub, 300);
  Side hs, gs;
  Link host(host_steam, hs.config());
  Link guest(guest_steam, gs.config());
  Udp server;
  REQUIRE(server.open(0, why));
  host.command("HOST " + std::to_string(server.port()) + " friends 27 - dauro");
  run({&host}, 2, {&hs});
  CHECK(hub.lobbies[host.lobby()].data["kind"] == "f");
  guest.command("JOIN " + word(hs.last("READY "), 1) + " 27");
  run({&guest, &host}, 10, {&hs, &gs});
  CHECK_FALSE(gs.last("OPEN ").empty());
}

TEST_CASE("steam_link: a Steam friends only host ignores EXPECT: nobody outside its lobby gets in by a Steam way") {
  std::string why;
  REQUIRE(net_start(why));
  Hub hub;
  FakeSteam host_steam(hub, 100), stranger_steam(hub, 300);
  host_steam.my_friends = {200};
  Side hs, ss;
  Link host(host_steam, hs.config());
  Link stranger(stranger_steam, ss.config());
  Udp server;
  REQUIRE(server.open(0, why));
  host.command("HOST " + std::to_string(server.port()) + " friendsonly 27 - dauro");
  run({&host}, 2, {&hs});
  REQUIRE_FALSE(hs.last("READY ").empty());
  host.command("EXPECT 300");   // (a non-friend the server would name: ignored)
  host.command("EXPECT 200");   // (even a friend: the lobby is the one door)
  CHECK(host.expected() == 0);
  stranger.command("MEET 27");
  stranger.command("DIAL 100");
  run({&stranger, &host}, 10, {&ss, &hs});
  CHECK(host.peers() == 0);
  CHECK_FALSE(stranger.open());
  CHECK(ss.last("OPEN ").empty());
  for (const std::string& line : hs.said) CHECK(word(line, 4) != "300");   // (no PEER line names it)
  CHECK(host.hosting());
}
