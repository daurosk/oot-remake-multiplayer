// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
// A fake Steam over 127.0.0.1 UDP (design-direct-connection-0144 phase 1), for a two-game run on one PC without two
// Steam accounts: each helper is a "member" whose id picks its port (base + id % 1000); a message waits a set delay
// after it arrives (one way: a round trip pays it twice). Sessions, accept and close behave as Steam's (the first message of an unknown member asks; it is
// held until accepted). Lobbies are only this program's own (HOST gets its READY; JOIN by Steam code does not work).
// Only for tests: never used unless OOT_COOP_TEST=1 (main.cpp, fake_steam_wanted).
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "steam_port.hpp"
#include "udp.hpp"

namespace sqsl {

struct FakeSteamConfig {
  SteamId id = 0;
  std::uint16_t base_port = 47000;
  std::uint64_t delay_ms = 0;
  std::function<std::uint64_t()> now_ms;
};

// The fake's settings from the environment: OOT_COOP_TEST=1 and OOT_COOP_FAKE_STEAM_ID (decimal, not 0) required;
// OOT_COOP_FAKE_STEAM_BASE (port, default 47000), OOT_COOP_FAKE_STEAM_DELAY_MS (default 0). False: the real Steam.
bool fake_steam_wanted(const std::function<const char*(const char*)>& env, FakeSteamConfig& out);

class UdpSteam : public SteamPort {
 public:
  explicit UdpSteam(FakeSteamConfig config);
  bool open(std::string& why);
  std::uint16_t port() const { return sock_.port(); }
  const Udp& socket() const { return sock_; }

  SteamId self() override { return config_.id; }
  void poll(std::vector<SteamEvent>& out) override;
  bool send(SteamId peer, int channel, const void* data, std::size_t size, bool reliable) override;
  void receive(int channel, std::vector<SteamMessage>& out, int max) override;
  void accept(SteamId peer) override;
  void close(SteamId peer) override;
  void create_lobby(LobbyType type, int max_members) override;
  void join_lobby(SteamId lobby) override;
  void leave_lobby(SteamId) override {}
  bool set_lobby_data(SteamId lobby, const std::string& key, const std::string& value) override;
  std::string lobby_data(SteamId lobby, const std::string& key) override;
  SteamId lobby_owner(SteamId lobby) override { return lobby == lobby_ ? config_.id : 0; }
  bool lobby_member(SteamId lobby, SteamId who) override { return lobby == lobby_ && who == config_.id; }
  void set_status(const std::string&) override {}
  void clear_status() override {}

 private:
  struct Held {
    std::uint64_t due = 0;
    SteamId peer = 0;
    int channel = 0;
    std::vector<std::uint8_t> data;
  };
  void pump();
  std::uint16_t port_of(SteamId id) const;
  std::uint64_t now() const;

  FakeSteamConfig config_;
  Udp sock_;
  std::deque<Held> out_, in_;   // waiting their delay: to send, and received
  std::vector<SteamEvent> events_;
  std::set<SteamId> talked_, accepted_, asked_;
  SteamId lobby_ = 0;
  std::map<std::string, std::string> lobby_data_;
};

}  // namespace sqsl
