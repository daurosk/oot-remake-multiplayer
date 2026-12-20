// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
// Steam's own library, loaded at run time through its flat C API (steam_api_flat.h of the Steamworks SDK 1.5x/1.6x).
// Only the few functions this program uses are declared, here and in steam_flat.cpp; no SDK header is used.
#pragma once

#include <memory>
#include <string>

#include "steam_port.hpp"

namespace sqsl {

class FlatSteam : public SteamPort {
 public:
  // Loads the library at dll, starts the Steam API for App 480 and turns direct (ICE) routes off, so only Valve's
  // relays carry traffic. Nothing (why set) when Steam is not running or the library is not one this program knows.
  static std::unique_ptr<FlatSteam> open(const std::string& dll, std::string& why);
  ~FlatSteam() override;

  // The relay network's state: "ready" once Steam measured its relays, else what it is doing.
  std::string relay_state();

  SteamId self() override;
  void poll(std::vector<SteamEvent>& out) override;
  bool send(SteamId peer, int channel, const void* data, std::size_t size, bool reliable) override;
  void receive(int channel, std::vector<SteamMessage>& out, int max) override;
  void accept(SteamId peer) override;
  void close(SteamId peer) override;
  void create_lobby(LobbyType type, int max_members) override;
  void join_lobby(SteamId lobby) override;
  void leave_lobby(SteamId lobby) override;
  bool set_lobby_data(SteamId lobby, const std::string& key, const std::string& value) override;
  std::string lobby_data(SteamId lobby, const std::string& key) override;
  SteamId lobby_owner(SteamId lobby) override;
  bool lobby_member(SteamId lobby, SteamId who) override;
  void set_status(const std::string& text) override;
  void clear_status() override;
  std::vector<FriendInLobby> friends_in_lobbies() override;
  bool request_lobby_data(SteamId lobby) override;
  bool can_check_friends() override;
  bool is_friend(SteamId who) override;

  struct Api;

 private:
  FlatSteam() = default;
  std::unique_ptr<Api> api_;
};

}  // namespace sqsl
