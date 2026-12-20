// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
// What the link needs from Steam: a narrow interface, so the tunnel logic is tested with a fake Steam
// (tests/steam_link_test.cpp) and only steam_flat.cpp touches the real library.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sqsl {

using SteamId = std::uint64_t;

enum class LobbyType { kPrivate = 0, kFriends = 1, kPublic = 2, kInvisible = 3 };

struct SteamMessage {
  SteamId peer = 0;
  std::vector<std::uint8_t> data;
};

struct SteamEvent {
  // kLobbyData: a lobby's data asked with request_lobby_data arrived (ok) or Steam could not get it.
  enum class Kind { kLobbyCreated, kLobbyEntered, kSessionRequest, kSessionFailed, kLobbyData };
  Kind kind = Kind::kLobbyCreated;
  bool ok = false;
  SteamId id = 0;   // the lobby (created, entered, data) or the peer (session request, failed)
};

// A Steam friend playing App 480 inside a lobby (design-steam-relay-0144 phase 2: Join a game's Steam friends).
struct FriendInLobby {
  SteamId id = 0;
  std::string name;   // the friend's Steam name
  SteamId lobby = 0;
};

class SteamPort {
 public:
  virtual ~SteamPort() = default;
  virtual SteamId self() = 0;
  // Steam's callbacks since the last poll, as events.
  virtual void poll(std::vector<SteamEvent>& out) = 0;
  virtual bool send(SteamId peer, int channel, const void* data, std::size_t size, bool reliable) = 0;
  // Appends up to max messages of one channel.
  virtual void receive(int channel, std::vector<SteamMessage>& out, int max) = 0;
  virtual void accept(SteamId peer) = 0;
  virtual void close(SteamId peer) = 0;
  virtual void create_lobby(LobbyType type, int max_members) = 0;
  virtual void join_lobby(SteamId lobby) = 0;
  virtual void leave_lobby(SteamId lobby) = 0;
  virtual bool set_lobby_data(SteamId lobby, const std::string& key, const std::string& value) = 0;
  virtual std::string lobby_data(SteamId lobby, const std::string& key) = 0;
  virtual SteamId lobby_owner(SteamId lobby) = 0;
  virtual bool lobby_member(SteamId lobby, SteamId who) = 0;
  // The "status" rich presence key friends see beside "Spacewar"; clear_status removes it.
  virtual void set_status(const std::string& text) = 0;
  virtual void clear_status() = 0;
  // Phase 2 (Steam friends): the friends playing App 480 in a lobby now, and a lobby's data asked for without
  // entering it (a kLobbyData event answers). A Steam library without these lists nobody: the Steam code still works.
  virtual std::vector<FriendInLobby> friends_in_lobbies() { return {}; }
  virtual bool request_lobby_data(SteamId) { return false; }
  // design-lobby-sections-0144 phase 2 (Steam friends only): whether the friends-list calls are there, and whether who
  // is one of this player's immediate friends (the same two calls friends_in_lobbies uses; no other Steam call).
  virtual bool can_check_friends() { return false; }
  virtual bool is_friend(SteamId) { return false; }
};

}  // namespace sqsl
