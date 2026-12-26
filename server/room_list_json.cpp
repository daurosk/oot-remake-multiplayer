#include "room_list_json.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include <enet/enet.h>

#include "coop/protocol/difficulty.hpp"
#include "coop/protocol/join_password.hpp"
#include "coop/protocol/messages/session.hpp"

namespace coop::server::relay {

namespace {

void put_unit(std::string& out, std::uint32_t unit) {
  char text[8];
  std::snprintf(text, sizeof text, "\\u%04x", static_cast<unsigned>(unit & 0xFFFFu));
  out += text;
}

// The character at `at` of UTF-8 `text`, `at` moved past it; U+FFFD and one byte on for what is no UTF-8.
std::uint32_t next_character(std::string_view text, std::size_t& at) {
  const auto byte = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(text[i])); };
  const std::uint32_t first = byte(at);
  std::size_t more = 0;
  std::uint32_t c = first, least = 0;
  if (first < 0x80) {
    ++at;
    return first;
  }
  if ((first & 0xE0u) == 0xC0u) more = 1, c = first & 0x1Fu, least = 0x80;
  else if ((first & 0xF0u) == 0xE0u) more = 2, c = first & 0x0Fu, least = 0x800;
  else if ((first & 0xF8u) == 0xF0u) more = 3, c = first & 0x07u, least = 0x10000;
  bool good = more != 0 && more < text.size() - at;
  for (std::size_t i = 1; good && i <= more; ++i) {
    good = (byte(at + i) & 0xC0u) == 0x80u;
    c = (c << 6) | (byte(at + i) & 0x3Fu);
  }
  if (!good || c < least || c > 0x10FFFFu || (c >= 0xD800u && c <= 0xDFFFu)) {
    ++at;
    return 0xFFFDu;
  }
  at += more + 1;
  return c;
}

const char* difficulty_word(std::uint16_t version) {
  using L = protocol::ListedDifficulty;
  switch (protocol::listing_difficulty(version)) {
    case L::automatic: return "automatic";
    case L::easy: return "easy";
    case L::normal: return "normal";
    case L::hard: return "hard";
    case L::custom: return "custom";
    case L::none: break;
  }
  return "";
}

const char* yes_no(bool v) { return v ? "true" : "false"; }

}  // namespace

std::string json_string(std::string_view text) {
  std::string out = "\"";
  for (std::size_t at = 0; at < text.size();) {
    const std::uint32_t c = next_character(text, at);
    if (c == '"' || c == '\\') {
      out += '\\';
      out += static_cast<char>(c);
    } else if (c >= 0x20 && c < 0x7F) {
      out += static_cast<char>(c);
    } else if (c < 0x10000u) {
      put_unit(out, c);
    } else {
      put_unit(out, 0xD800u + ((c - 0x10000u) >> 10));
      put_unit(out, 0xDC00u + ((c - 0x10000u) & 0x3FFu));
    }
  }
  return out + "\"";
}

std::string rooms_json(const RoomList& list, const std::string& relay, std::uint16_t mine, std::uint64_t now_s,
                       const protocol::OfficialPublicKey& key) {
  struct Row {
    const RoomEntry* entry = nullptr;
    bool is_public = false;
    bool official = false;
  };
  std::vector<Row> rows;
  for (const RoomEntry& e : list.rooms) {
    if (const auto name = normalize_room(e.room); !name || *name != e.room) continue;   // (it goes into a join line)
    Row r{&e, (e.version & protocol::kPublicListingBit) != 0, false};
    if (r.is_public) {
      for (const RoomProof& p : list.proofs) {
        if (room_key(p.room) == room_key(e.room) &&
            protocol::official_check(key, relay, e.room, e.version, protocol::OfficialProof{p.time_s, p.signature}, now_s)) {
          r.official = true;
        }
      }
    }
    rows.push_back(r);
  }
  const auto rank = [](const Row& r) { return r.official ? 0 : r.is_public ? 1 : 2; };
  std::stable_sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) { return rank(a) < rank(b); });
  if (rows.size() > kMaxPrintedRooms) rows.resize(kMaxPrintedRooms);

  std::string out = "{\"list\":1,\"relay\":" + json_string(relay) + ",\"protocol\":" + std::to_string(mine) + ",\"rooms\":[";
  bool first = true;
  for (const Row& r : rows) {
    const RoomEntry& e = *r.entry;
    const std::uint16_t theirs = protocol::listing_protocol(e.version);
    const bool room_left = e.max_players == 0 || e.players < e.max_players;
    std::string world;
    for (const RoomTag& t : list.tags) {
      if (room_key(t.room) == room_key(e.room)) world = t.tag;
    }
    std::string join = e.room + "@" + relay;
    if (r.is_public) join += " " + protocol::public_join_password(e.room);
    if (!first) out += ",";
    first = false;
    out += "{\"room\":" + json_string(e.room) + ",\"host\":" + json_string(e.host) +
           ",\"players\":" + std::to_string(e.players) + ",\"max\":" + std::to_string(e.max_players) +
           ",\"public\":" + yes_no(r.is_public) + ",\"official\":" + yes_no(r.official) +
           ",\"protocol\":" + std::to_string(theirs) + ",\"version\":\"" +
           (theirs == mine ? "same" : theirs > mine ? "newer" : "older") + "\",\"joinable\":" +
           yes_no(theirs == mine && room_left) + ",\"difficulty\":\"" + difficulty_word(e.version) +
           "\",\"scaled\":" + yes_no(!protocol::listing_not_scaled(e.version)) + ",\"world\":" + json_string(world) +
           ",\"join\":" + json_string(join) + "}";
  }
  return out + "]}";
}

ListRoomsAnswer list_rooms_answer(const std::string& relay, std::optional<std::uint32_t> bind, std::uint32_t limit_ms) {
  std::string host;
  std::uint16_t port = 0;
  if (!parse_relay_address(relay, host, port)) {
    return {kListRoomsBadRelay, {}, "that is not a relay's address (for example relay.example.net:27530)"};
  }
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(limit_ms);
  ENetAddress at{};
  if (enet_address_set_host(&at, host.c_str()) != 0) {
    return {kListRoomsNoAnswer, {}, "the relay's name was not found: is this PC online?"};
  }
  at.port = port;
  const auto list = list_rooms_on_relay(at, [&] { return std::chrono::steady_clock::now() >= until; }, true, bind, true);
  if (!list) return {kListRoomsNoAnswer, {}, "no answer from the relay: is this PC online, and is the relay running?"};
  return {0, rooms_json(*list, protocol::official_relay_name(host, port), protocol::kProtocolVersion, protocol::official_now_s()),
          {}};
}

int list_rooms_main(const std::string& relay) {
  if (enet_initialize() != 0) {
    std::fprintf(stderr, "coop_server: --list-rooms: no network on this PC\n");
    return kListRoomsNoAnswer;
  }
  // (on a thread of its own: a name lookup has no time limit)
  auto promise = std::make_shared<std::promise<ListRoomsAnswer>>();
  std::future<ListRoomsAnswer> coming = promise->get_future();
  std::thread([promise, relay] { promise->set_value(list_rooms_answer(relay)); }).detach();
  ListRoomsAnswer answer{kListRoomsNoAnswer, {}, "no answer in time: is this PC online?"};
  if (coming.wait_for(std::chrono::milliseconds(kListRoomsLimitMs + 2000)) == std::future_status::ready) answer = coming.get();
  if (answer.exit == 0) std::printf("%s\n", answer.out.c_str());
  else std::fprintf(stderr, "coop_server: --list-rooms: %s\n", answer.why.c_str());
  std::fflush(stdout);
  std::fflush(stderr);
  std::_Exit(answer.exit);   // (the thread may still wait for a name)
}

}  // namespace coop::server::relay
