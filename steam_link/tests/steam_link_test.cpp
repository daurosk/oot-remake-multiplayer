// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
// The tunnel with a fake Steam: lobbies, sessions and messages in memory; the game's sockets are real 127.0.0.1.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <cctype>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "code.hpp"
#include "find_dll.hpp"
#include "link.hpp"

using namespace sqsl;

namespace {

struct Hub {
  struct Lobby {
    SteamId owner = 0;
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
  void create_lobby(LobbyType, int) override {
    const SteamId id = hub_.next_lobby++;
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
  std::string status;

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

TEST_CASE("steam_link: a guest plays through the host's lobby; the server sees it at 127.0.0.1") {
  std::string why;
  REQUIRE(net_start(why));
  Hub hub;
  FakeSteam host_steam(hub, 100), guest_steam(hub, 200);
  Side hs, gs;
  Link host(host_steam, hs.config());
  Link guest(guest_steam, gs.config());
  Udp server;
  REQUIRE(server.open(0, why));
  host.command("HOST " + std::to_string(server.port()) + " friends 27 dauro");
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
  CHECK(hs.last("PEER ") == "PEER 1 in");
  const auto port = static_cast<std::uint16_t>(std::stoi(word(open, 1)));
  CHECK(port == guest.guest_port());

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
  CHECK(hs.last("PEER ") == "PEER 1 out");
  CHECK(host.peers() == 0);
}

TEST_CASE("steam_link: nobody outside the lobby gets a way in") {
  std::string why;
  REQUIRE(net_start(why));
  Hub hub;
  FakeSteam host_steam(hub, 100), stranger(hub, 300);
  Side hs;
  Link host(host_steam, hs.config());
  host.command("HOST 27015 public 27");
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
  host.command("HOST 27015 friends 26");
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
  host.command("HOST 27015 friends 27");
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
  host.command("HOST 27015 friends 27");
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
