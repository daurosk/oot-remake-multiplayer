// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
#include "steam_flat.hpp"

#include "find_dll.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace sqsl {
namespace {

// SteamNetworkingIdentity (136 bytes, packed): a SteamID identity is type 16, size 8, the id.
struct Identity {
  std::int32_t type = 0;
  std::int32_t size = 0;
  std::uint64_t steam_id = 0;
  std::uint8_t rest[120] = {};
};
static_assert(sizeof(Identity) == 136, "SteamNetworkingIdentity is 136 bytes");
constexpr std::int32_t kIdentitySteamId = 16;

Identity identity_of(SteamId id) {
  Identity out;
  out.type = kIdentitySteamId;
  out.size = 8;
  out.steam_id = id;
  return out;
}

// The start of SteamNetworkingMessage_t: data, size, connection, the sender's identity.
struct NetMessage {
  void* data;
  std::int32_t size;
  std::uint32_t connection;
  Identity peer;
};
static_assert(offsetof(NetMessage, peer) == 16, "SteamNetworkingMessage_t::m_identityPeer at 16");

// CallbackMsg_t and SteamAPICallCompleted_t (the same offsets with either packing Steam uses).
struct CallbackMsg {
  std::int32_t user;
  std::int32_t callback;
  std::uint8_t* param;
  std::int32_t param_size;
};
struct CallCompleted {
  std::uint64_t call;
  std::int32_t callback;
  std::uint32_t param_size;
};

constexpr int kCallCompleted = 703;    // SteamAPICallCompleted_t
constexpr int kLobbyEnter = 504;       // LobbyEnter_t
constexpr int kLobbyCreated = 513;     // LobbyCreated_t
constexpr int kLobbyDataUpdate = 505;  // LobbyDataUpdate_t: lobby id at 0, member at 8, success at 16 (both packings)
constexpr int kFriendFlagImmediate = 4;   // k_EFriendFlagImmediate: real friends
constexpr std::uint32_t kSpacewar = 480;  // the low 24 bits of a CGameID are its app id
constexpr int kSessionRequest = 1251;  // SteamNetworkingMessagesSessionRequest_t
constexpr int kSessionFailed = 1252;   // SteamNetworkingMessagesSessionFailed_t
constexpr int kResultOk = 1;
constexpr int kEnterSuccess = 1;
constexpr int kConfigIceEnable = 104;  // k_ESteamNetworkingConfig_P2P_Transport_ICE_Enable
constexpr int kIceDisable = 0;
constexpr int kAvailabilityCurrent = 100;
constexpr int kSendUnreliableNoNagle = 1;
constexpr int kSendReliable = 8;
constexpr int kSendAutoRestartBrokenSession = 32;

using VoidFn = void (*)();
using BoolFn = bool (*)();
using InitFlatFn = int (*)(char* error_1024);
using PipeFn = std::int32_t (*)();
using MdRunFn = void (*)(std::int32_t);
using MdNextFn = bool (*)(std::int32_t, CallbackMsg*);
using MdFreeFn = void (*)(std::int32_t);
using MdResultFn = bool (*)(std::int32_t, std::uint64_t, void*, int, int, bool*);
using AccessorFn = void* (*)();
using GetIdFn = std::uint64_t (*)(void*);
using NmSendFn = int (*)(void*, const Identity*, const void*, std::uint32_t, int, int);
using NmReceiveFn = int (*)(void*, int, NetMessage**, int);
using NmSessionFn = bool (*)(void*, const Identity*);
using MsgReleaseFn = void (*)(NetMessage*);
using NuInitRelayFn = void (*)(void*);
using NuRelayStatusFn = int (*)(void*, void*);
using NuSetIntFn = bool (*)(void*, int, std::int32_t);
using MmCreateFn = std::uint64_t (*)(void*, int, int);
using MmJoinFn = std::uint64_t (*)(void*, std::uint64_t);
using MmLeaveFn = void (*)(void*, std::uint64_t);
using MmSetDataFn = bool (*)(void*, std::uint64_t, const char*, const char*);
using MmGetDataFn = const char* (*)(void*, std::uint64_t, const char*);
using MmOwnerFn = std::uint64_t (*)(void*, std::uint64_t);
using MmCountFn = int (*)(void*, std::uint64_t);
using MmMemberFn = std::uint64_t (*)(void*, std::uint64_t, int);
using FrSetRpFn = bool (*)(void*, const char*, const char*);
using FrClearRpFn = void (*)(void*);
using FrCountFn = int (*)(void*, int);
using FrByIndexFn = std::uint64_t (*)(void*, int, int);
using FrGameFn = bool (*)(void*, std::uint64_t, void*);   // FriendGameInfo_t (24 bytes; lobby id at 16)
using FrNameFn = const char* (*)(void*, std::uint64_t);
using MmRequestDataFn = bool (*)(void*, std::uint64_t);

}  // namespace

struct FlatSteam::Api {
#ifdef _WIN32
  HMODULE lib = nullptr;
#else
  void* lib = nullptr;
#endif
  bool started = false;
  std::int32_t pipe = 0;
  void* user = nullptr;
  void* friends = nullptr;
  void* matchmaking = nullptr;
  void* messages = nullptr;
  void* utils = nullptr;

  VoidFn shutdown = nullptr;
  PipeFn get_pipe = nullptr;
  VoidFn md_init = nullptr;
  MdRunFn md_run = nullptr;
  MdNextFn md_next = nullptr;
  MdFreeFn md_free = nullptr;
  MdResultFn md_result = nullptr;
  GetIdFn user_id = nullptr;
  NmSendFn nm_send = nullptr;
  NmReceiveFn nm_receive = nullptr;
  NmSessionFn nm_accept = nullptr;
  NmSessionFn nm_close = nullptr;
  MsgReleaseFn msg_release = nullptr;
  NuInitRelayFn nu_init_relay = nullptr;
  NuRelayStatusFn nu_relay_status = nullptr;
  NuSetIntFn nu_set_int = nullptr;
  MmCreateFn mm_create = nullptr;
  MmJoinFn mm_join = nullptr;
  MmLeaveFn mm_leave = nullptr;
  MmSetDataFn mm_set_data = nullptr;
  MmGetDataFn mm_get_data = nullptr;
  MmOwnerFn mm_owner = nullptr;
  MmCountFn mm_count = nullptr;
  MmMemberFn mm_member = nullptr;
  FrSetRpFn fr_set_rp = nullptr;
  FrClearRpFn fr_clear_rp = nullptr;
  // Phase 2 (Steam friends), not needed for a Steam code: a library without them lists no friends.
  FrCountFn fr_count = nullptr;
  FrByIndexFn fr_by_index = nullptr;
  FrGameFn fr_game = nullptr;
  FrNameFn fr_name = nullptr;
  MmRequestDataFn mm_request_data = nullptr;

  std::uint64_t create_call = 0, join_call = 0;

  void* symbol(const char* name) const {
#ifdef _WIN32
    return reinterpret_cast<void*>(GetProcAddress(lib, name));
#else
    return dlsym(lib, name);
#endif
  }
  template <class F>
  bool get(F& out, const char* name) {
    out = reinterpret_cast<F>(symbol(name));
    return out != nullptr;
  }
  // The first of several versioned accessors the library has (SDK versions name them differently).
  void* interface_of(std::initializer_list<const char*> names) {
    for (const char* n : names) {
      if (auto f = reinterpret_cast<AccessorFn>(symbol(n))) {
        if (void* p = f()) return p;
      }
    }
    return nullptr;
  }
};

namespace {
bool set_env(const char* key, const char* value) {
#ifdef _WIN32
  return SetEnvironmentVariableA(key, value) != 0;
#else
  return setenv(key, value, 1) == 0;
#endif
}
}  // namespace

std::unique_ptr<FlatSteam> FlatSteam::open(const std::string& dll, std::string& why) {
  std::unique_ptr<FlatSteam> s(new FlatSteam());
  s->api_ = std::make_unique<Api>();
  Api& a = *s->api_;
#ifdef _WIN32
  a.lib = LoadLibraryW(path_from_utf8(dll).c_str());   // dll is UTF-8 (find_dll.hpp)
#else
  a.lib = dlopen(dll.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
  if (a.lib == nullptr) {
    why = "Steam's library did not load: " + dll;
    return nullptr;
  }
  // App 480 (Spacewar): Valve's shared test app, the one a mod may use (steam_appid.txt says the same).
  set_env("SteamAppId", "480");
  set_env("SteamGameId", "480");
  InitFlatFn init_flat = nullptr;
  BoolFn init_old = nullptr;
  a.get(init_flat, "SteamAPI_InitFlat");
  a.get(init_old, "SteamAPI_Init");
  if (init_flat == nullptr && init_old == nullptr) {
    why = "that steam_api library is too old (no SteamAPI_Init)";
    return nullptr;
  }
  if (init_flat != nullptr) {
    char error[1024] = {};
    if (init_flat(error) != 0) {
      why = std::string("Steam did not start (is Steam running and signed in?): ") + error;
      return nullptr;
    }
  } else if (!init_old()) {
    why = "Steam did not start (is Steam running and signed in?)";
    return nullptr;
  }
  a.started = true;
  bool ok = a.get(a.shutdown, "SteamAPI_Shutdown") && a.get(a.get_pipe, "SteamAPI_GetHSteamPipe") &&
            a.get(a.md_init, "SteamAPI_ManualDispatch_Init") &&
            a.get(a.md_run, "SteamAPI_ManualDispatch_RunFrame") &&
            a.get(a.md_next, "SteamAPI_ManualDispatch_GetNextCallback") &&
            a.get(a.md_free, "SteamAPI_ManualDispatch_FreeLastCallback") &&
            a.get(a.md_result, "SteamAPI_ManualDispatch_GetAPICallResult") &&
            a.get(a.user_id, "SteamAPI_ISteamUser_GetSteamID") &&
            a.get(a.nm_send, "SteamAPI_ISteamNetworkingMessages_SendMessageToUser") &&
            a.get(a.nm_receive, "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel") &&
            a.get(a.nm_accept, "SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser") &&
            a.get(a.nm_close, "SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser") &&
            a.get(a.msg_release, "SteamAPI_SteamNetworkingMessage_t_Release") &&
            a.get(a.nu_init_relay, "SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess") &&
            a.get(a.nu_relay_status, "SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus") &&
            a.get(a.nu_set_int, "SteamAPI_ISteamNetworkingUtils_SetGlobalConfigValueInt32") &&
            a.get(a.mm_create, "SteamAPI_ISteamMatchmaking_CreateLobby") &&
            a.get(a.mm_join, "SteamAPI_ISteamMatchmaking_JoinLobby") &&
            a.get(a.mm_leave, "SteamAPI_ISteamMatchmaking_LeaveLobby") &&
            a.get(a.mm_set_data, "SteamAPI_ISteamMatchmaking_SetLobbyData") &&
            a.get(a.mm_get_data, "SteamAPI_ISteamMatchmaking_GetLobbyData") &&
            a.get(a.mm_owner, "SteamAPI_ISteamMatchmaking_GetLobbyOwner") &&
            a.get(a.mm_count, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers") &&
            a.get(a.mm_member, "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex") &&
            a.get(a.fr_set_rp, "SteamAPI_ISteamFriends_SetRichPresence") &&
            a.get(a.fr_clear_rp, "SteamAPI_ISteamFriends_ClearRichPresence");
  if (!ok) {
    why = "that steam_api library lacks a function this program needs (an SDK older than 1.50?)";
    return nullptr;
  }
  a.get(a.fr_count, "SteamAPI_ISteamFriends_GetFriendCount");
  a.get(a.fr_by_index, "SteamAPI_ISteamFriends_GetFriendByIndex");
  a.get(a.fr_game, "SteamAPI_ISteamFriends_GetFriendGamePlayed");
  a.get(a.fr_name, "SteamAPI_ISteamFriends_GetFriendPersonaName");
  a.get(a.mm_request_data, "SteamAPI_ISteamMatchmaking_RequestLobbyData");
  a.user = a.interface_of({"SteamAPI_SteamUser_v023", "SteamAPI_SteamUser_v022", "SteamAPI_SteamUser_v021",
                           "SteamAPI_SteamUser_v020"});
  a.friends = a.interface_of({"SteamAPI_SteamFriends_v018", "SteamAPI_SteamFriends_v017"});
  a.matchmaking = a.interface_of({"SteamAPI_SteamMatchmaking_v009"});
  a.messages = a.interface_of({"SteamAPI_SteamNetworkingMessages_SteamAPI_v002"});
  a.utils = a.interface_of({"SteamAPI_SteamNetworkingUtils_SteamAPI_v004", "SteamAPI_SteamNetworkingUtils_SteamAPI_v003"});
  if (a.user == nullptr || a.friends == nullptr || a.matchmaking == nullptr || a.messages == nullptr ||
      a.utils == nullptr) {
    why = "that steam_api library has none of the interface versions this program knows";
    return nullptr;
  }
  a.md_init();
  a.pipe = a.get_pipe();
  // Only Valve's relays: no direct route, so neither PC learns the other's address.
  if (!a.nu_set_int(a.utils, kConfigIceEnable, kIceDisable)) {
    why = "Steam did not take the no-direct-route setting";
    return nullptr;
  }
  a.nu_init_relay(a.utils);
  return s;
}

FlatSteam::~FlatSteam() {
  if (api_ && api_->started && api_->shutdown) api_->shutdown();
#ifdef _WIN32
  if (api_ && api_->lib) FreeLibrary(api_->lib);
#else
  if (api_ && api_->lib) dlclose(api_->lib);
#endif
}

std::string FlatSteam::relay_state() {
  alignas(8) unsigned char status[512] = {};   // SteamRelayNetworkStatus_t (272 bytes) with room to spare
  const int availability = api_->nu_relay_status(api_->utils, status);
  if (availability == kAvailabilityCurrent) return "ready";
  return "waiting (" + std::to_string(availability) + ")";
}

SteamId FlatSteam::self() { return api_->user_id(api_->user); }

void FlatSteam::poll(std::vector<SteamEvent>& out) {
  Api& a = *api_;
  a.md_run(a.pipe);
  CallbackMsg msg{};
  while (a.md_next(a.pipe, &msg)) {
    const std::uint8_t* p = msg.param;
    const int size = msg.param_size;
    if (msg.callback == kCallCompleted && p != nullptr && size >= static_cast<int>(sizeof(CallCompleted))) {
      CallCompleted done;
      std::memcpy(&done, p, sizeof done);
      std::vector<std::uint8_t> result(done.param_size + 8u);
      bool failed = true;
      const bool got = a.md_result(a.pipe, done.call, result.data(), static_cast<int>(done.param_size),
                                   done.callback, &failed);
      if (done.callback == kLobbyCreated && done.call == a.create_call) {
        // LobbyCreated_t: EResult, then the lobby id at 8 (Windows, 8-byte packing) or 4 (Linux, 4-byte).
        SteamEvent e;
        e.kind = SteamEvent::Kind::kLobbyCreated;
        std::int32_t result_code = 0;
        std::memcpy(&result_code, result.data(), 4);
        std::memcpy(&e.id, result.data() + (done.param_size >= 16 ? 8 : 4), 8);
        e.ok = got && !failed && result_code == kResultOk;
        out.push_back(e);
      } else if (done.callback == kLobbyEnter && done.call == a.join_call) {
        // LobbyEnter_t: lobby id at 0, the room enter response at 16 (both packings).
        SteamEvent e;
        e.kind = SteamEvent::Kind::kLobbyEntered;
        std::uint32_t response = 0;
        std::memcpy(&e.id, result.data(), 8);
        std::memcpy(&response, result.data() + 16, 4);
        e.ok = got && !failed && response == kEnterSuccess;
        out.push_back(e);
      }
    } else if (msg.callback == kLobbyDataUpdate && p != nullptr && size >= 17) {
      // (only the lobby's own data: a member's data update names that member at 8)
      std::uint64_t lobby = 0, member = 0;
      std::memcpy(&lobby, p, 8);
      std::memcpy(&member, p + 8, 8);
      if (lobby != 0 && member == lobby) {
        SteamEvent e;
        e.kind = SteamEvent::Kind::kLobbyData;
        e.ok = p[16] != 0;
        e.id = lobby;
        out.push_back(e);
      }
    } else if ((msg.callback == kSessionRequest || msg.callback == kSessionFailed) && p != nullptr &&
               size >= 16) {
      // Both start with the peer's identity (a SteamNetConnectionInfo_t's first field for the failed one).
      // (field by field: Identity has member initializers, so gcc -Wclass-memaccess refuses a memcpy into it)
      Identity who;
      std::memcpy(&who.type, p, 4);
      std::memcpy(&who.size, p + 4, 4);
      std::memcpy(&who.steam_id, p + 8, 8);
      if (who.type == kIdentitySteamId) {
        SteamEvent e;
        e.kind = msg.callback == kSessionRequest ? SteamEvent::Kind::kSessionRequest
                                                 : SteamEvent::Kind::kSessionFailed;
        e.ok = true;
        e.id = who.steam_id;
        out.push_back(e);
      }
    }
    a.md_free(a.pipe);
  }
}

bool FlatSteam::send(SteamId peer, int channel, const void* data, std::size_t size, bool reliable) {
  const Identity who = identity_of(peer);
  const int flags = (reliable ? kSendReliable : kSendUnreliableNoNagle) | kSendAutoRestartBrokenSession;
  return api_->nm_send(api_->messages, &who, data, static_cast<std::uint32_t>(size), flags, channel) == kResultOk;
}

void FlatSteam::receive(int channel, std::vector<SteamMessage>& out, int max) {
  NetMessage* got[64];
  const int count = api_->nm_receive(api_->messages, channel, got, max < 64 ? max : 64);
  for (int i = 0; i < count; ++i) {
    NetMessage* m = got[i];
    if (m->peer.type == kIdentitySteamId && m->size >= 0) {
      SteamMessage s;
      s.peer = m->peer.steam_id;
      const auto* d = static_cast<const std::uint8_t*>(m->data);
      s.data.assign(d, d + m->size);
      out.push_back(std::move(s));
    }
    api_->msg_release(m);
  }
}

void FlatSteam::accept(SteamId peer) {
  const Identity who = identity_of(peer);
  api_->nm_accept(api_->messages, &who);
}

void FlatSteam::close(SteamId peer) {
  const Identity who = identity_of(peer);
  api_->nm_close(api_->messages, &who);
}

void FlatSteam::create_lobby(LobbyType type, int max_members) {
  api_->create_call = api_->mm_create(api_->matchmaking, static_cast<int>(type), max_members);
}

void FlatSteam::join_lobby(SteamId lobby) { api_->join_call = api_->mm_join(api_->matchmaking, lobby); }

void FlatSteam::leave_lobby(SteamId lobby) { api_->mm_leave(api_->matchmaking, lobby); }

bool FlatSteam::set_lobby_data(SteamId lobby, const std::string& key, const std::string& value) {
  return api_->mm_set_data(api_->matchmaking, lobby, key.c_str(), value.c_str());
}

std::string FlatSteam::lobby_data(SteamId lobby, const std::string& key) {
  const char* v = api_->mm_get_data(api_->matchmaking, lobby, key.c_str());
  return v != nullptr ? std::string(v) : std::string();
}

SteamId FlatSteam::lobby_owner(SteamId lobby) { return api_->mm_owner(api_->matchmaking, lobby); }

bool FlatSteam::lobby_member(SteamId lobby, SteamId who) {
  const int n = api_->mm_count(api_->matchmaking, lobby);
  for (int i = 0; i < n; ++i) {
    if (api_->mm_member(api_->matchmaking, lobby, i) == who) return true;
  }
  return false;
}

void FlatSteam::set_status(const std::string& text) { api_->fr_set_rp(api_->friends, "status", text.c_str()); }

void FlatSteam::clear_status() { api_->fr_clear_rp(api_->friends); }

std::vector<FriendInLobby> FlatSteam::friends_in_lobbies() {
  std::vector<FriendInLobby> out;
  Api& a = *api_;
  if (!a.fr_count || !a.fr_by_index || !a.fr_game || !a.fr_name) return out;
  const int n = a.fr_count(a.friends, kFriendFlagImmediate);
  for (int i = 0; i < n && i < 2000; ++i) {
    const std::uint64_t id = a.fr_by_index(a.friends, i, kFriendFlagImmediate);
    // FriendGameInfo_t: CGameID at 0, IP at 8, ports at 12 and 14, the lobby's id at 16 (both packings)
    alignas(8) std::uint8_t info[32] = {};
    if (id == 0 || !a.fr_game(a.friends, id, info)) continue;
    std::uint64_t game = 0, lobby = 0;
    std::memcpy(&game, info, 8);
    std::memcpy(&lobby, info + 16, 8);
    if ((game & 0xFFFFFFu) != kSpacewar || lobby == 0) continue;
    const char* name = a.fr_name(a.friends, id);
    out.push_back({id, name != nullptr ? std::string(name) : std::string(), lobby});
  }
  return out;
}

bool FlatSteam::request_lobby_data(SteamId lobby) {
  return api_->mm_request_data != nullptr && api_->mm_request_data(api_->matchmaking, lobby);
}

bool FlatSteam::can_check_friends() { return api_->fr_count != nullptr && api_->fr_by_index != nullptr; }

bool FlatSteam::is_friend(SteamId who) {
  Api& a = *api_;
  if (who == 0 || !can_check_friends()) return false;
  const int n = a.fr_count(a.friends, kFriendFlagImmediate);
  for (int i = 0; i < n && i < 2000; ++i) {
    if (a.fr_by_index(a.friends, i, kFriendFlagImmediate) == who) return true;
  }
  return false;
}

}  // namespace sqsl
