#pragma once

// `coop_server --list-rooms <relay>` (docs/play-online.md "The relay's room list"): the relay's public room list for the
// kit's launcher, asked with the same list_rooms_on_relay the game uses, printed as one line of JSON. It starts no
// server and opens nothing: one socket that asks, a time limit, then the program ends.
//
// Every name in the list was typed by a stranger. The JSON is plain ASCII whatever they typed: each other character is
// a \u escape, bytes that are no UTF-8 are U+FFFD, and a room whose name is no room name is left out.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "coop/protocol/official_mark.hpp"
#include "relay_link.hpp"

namespace coop::server::relay {

// The exit codes of --list-rooms (an older coop_server says "unknown argument" and ends with 2).
inline constexpr int kListRoomsBadRelay = 2;
inline constexpr int kListRoomsNoAnswer = 3;
// The whole ask, in ms: a silent relay is given up after about 3 s, a slow one after this.
inline constexpr std::uint32_t kListRoomsLimitMs = 8000;
// At most this many rooms are printed (the project's relay lists at most kMaxListedRooms; another one may say more).
inline constexpr std::size_t kMaxPrintedRooms = 100;

// `text` as a JSON string with its quotes, ASCII only.
std::string json_string(std::string_view text);

// The list as JSON. `relay`: "host:port" as asked (parse_relay_address's). `mine`: this kit's protocol version.
// {"list":1,"relay":"...","protocol":31,"rooms":[{"room","host","players","max","public","official","protocol",
//  "version":"same|older|newer","joinable","difficulty":"|automatic|easy|normal|hard|custom","scaled","world","join"}]}
// Official first, then public games, then those that ask the host's password (the relay's order kept within each), as
// the game shows them. "join": what the game's "Paste code and join" takes: "room@relay" and, for a public game, a space
// and its password (protocol::public_join_password, made from the room's name: no one types it); a private game's line
// has none, its host gives it.
std::string rooms_json(const RoomList& list, const std::string& relay, std::uint16_t mine, std::uint64_t now_s,
                       const protocol::OfficialPublicKey& key = protocol::kOfficialPublicKey);

struct ListRoomsAnswer {
  int exit = 0;
  std::string out;   // the JSON (exit 0), else empty
  std::string why;   // one plain reason (exit not 0), else empty
};
// Asks the relay typed as `relay`. ENet must be started. `bind`: as for lookup_on_relay.
ListRoomsAnswer list_rooms_answer(const std::string& relay, std::optional<std::uint32_t> bind = std::nullopt,
                                  std::uint32_t limit_ms = kListRoomsLimitMs);

// The program's part: ENet started, the ask, the answer printed (stdout: the JSON; stderr: the reason). Returns the exit
// code. A name lookup that hangs is left behind: the program ends 2 s after the limit whatever it waits for.
int list_rooms_main(const std::string& relay);

}  // namespace coop::server::relay
