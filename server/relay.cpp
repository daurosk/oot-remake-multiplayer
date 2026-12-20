#include "relay.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <utility>

#include "bind_host.hpp"
#include "coop/protocol/join_password.hpp"
#include "coop/protocol/os_random.hpp"
#include "coop/protocol/player_id.hpp"

namespace coop::server::relay {

namespace {

// The address part, the same on every platform ENet runs on (the first
// dotted part is in the first byte in memory).
std::uint32_t first_bytes_value(std::uint32_t enet_host) {
  unsigned char b[4];
  std::memcpy(b, &enet_host, 4);
  return (std::uint32_t{b[0]} << 24) | (std::uint32_t{b[1]} << 16) | (std::uint32_t{b[2]} << 8) | b[3];
}

// A relay run at home: its guests at a private address, or on its own PC, are not held to the limits for one address.
bool is_home_address(std::uint32_t enet_host) {
  const std::uint32_t v = first_bytes_value(enet_host);
  return protocol::is_same_network_ipv4(v) || (v >> 24) == 127;
}

// A lookup's target as the wrong-lookup window keeps it (FNV-1a 64: the same text is the same number on every relay).
std::uint64_t target_hash(char kind, const std::string& text) {
  std::uint64_t h = 0xcbf29ce484222325ull;
  const auto mix = [&h](unsigned char c) { h = (h ^ c) * 0x100000001b3ull; };
  mix(static_cast<unsigned char>(kind));
  for (const char c : text) mix(static_cast<unsigned char>(c));
  return h;
}

}  // namespace

std::string address_text(std::uint32_t enet_host) {
  const std::uint32_t v = first_bytes_value(enet_host);
  return std::to_string(v >> 24) + "." + std::to_string((v >> 16) & 255u) + "." +
         std::to_string((v >> 8) & 255u) + "." + std::to_string(v & 255u);
}

Relay::Relay(RelayConfig config) : config_(std::move(config)) {
  if (!config_.random) config_.random = protocol::os_random_u64;
  protocol::os_random(source_secret_);  // (not config_.random: its numbers stay the join codes' alone)
  if (config_.source_secret) source_secret_ = *config_.source_secret;
}

std::optional<std::array<std::uint8_t, 32>> load_or_make_source_key(const std::string& path, std::string& note) {
  const std::filesystem::path file(std::u8string(path.begin(), path.end()));
  std::array<std::uint8_t, 32> key{};
  std::error_code ec;
  if (std::filesystem::is_regular_file(file, ec)) {
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
      while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
      if (line.empty() || line[0] == '#') continue;
      if (line.size() != 64 || line.find_first_not_of("0123456789abcdef") != std::string::npos) break;
      for (std::size_t i = 0; i < key.size(); ++i) {
        key[i] = static_cast<std::uint8_t>(std::stoi(line.substr(2 * i, 2), nullptr, 16));
      }
      return key;
    }
    note = "the source key file does not read: a new one is made (guests' source tags change once)";
  }
  key = protocol::random_nonce();
  std::filesystem::create_directories(file.parent_path(), ec);
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  out << "# The relay's source-tag secret (design-perma-ban-0144): keeps guests' tags over restarts. Never share it.\n"
      << protocol::id_hex(key) << "\n";
  if (!out.good()) {
    note = "the source key could not be written: guests' source tags change at the next start";
    return std::nullopt;
  }
  if (note.empty()) note = "a new source key was made";
  return key;
}

GuestSource Relay::source_of(std::uint32_t address) const {
  // The address part only (not the port): a guest that comes back from a new port is the same guest.
  const std::uint32_t v = first_bytes_value(address);
  const std::uint8_t bytes[4] = {static_cast<std::uint8_t>(v >> 24), static_cast<std::uint8_t>(v >> 16),
                                 static_cast<std::uint8_t>(v >> 8), static_cast<std::uint8_t>(v)};
  const auto mac = protocol::hmac_sha256(source_secret_, std::span<const std::uint8_t>(bytes, 4));
  GuestSource out{};
  std::copy_n(mac.begin(), out.size(), out.begin());
  return out;
}

void Relay::say(const std::string& text) const {
  if (config_.log) config_.log(text);
}

bool Relay::over_limit(std::map<std::uint32_t, Tries>& tries, std::uint32_t address,
                       std::uint32_t limit, std::uint64_t now_ms, bool count, std::uint64_t window_ms) {
  Tries& t = tries[address];
  if (t.count == 0 || now_ms - t.window_start >= (window_ms != 0 ? window_ms : config_.window_ms)) {
    t.window_start = now_ms;
    t.count = 0;
    t.said = false;
  }
  if (t.count >= limit) return true;
  if (count) ++t.count;
  return false;
}

LookupResult Relay::judge_lookup(std::uint32_t address, bool right, std::uint64_t key, const std::string& what,
                                 const char* asked, std::uint64_t now_ms, bool& over) {
  over = false;
  auto it = lookups_.find(address);
  if (it != lookups_.end() && now_ms - it->second.window_start >= config_.window_ms) {
    lookups_.erase(it);
    it = lookups_.end();
  }
  const std::size_t limit = config_.lookups_per_window;
  const std::size_t shut = limit + config_.lookups_extra_per_window;
  // Turned away: nothing is looked at, so a right answer tells a guesser nothing.
  if (it != lookups_.end() && it->second.wrong.size() >= shut) {
    ++stats_.lookups_limited;
    return LookupResult::kSlowDown;
  }
  // A right target never opens or grows a window; over the first limit it still gets in.
  if (right) {
    over = it != lookups_.end() && it->second.wrong.size() >= limit;
    return LookupResult::kOk;
  }
  if (it == lookups_.end()) {
    it = lookups_.emplace(address, Guesses{}).first;
    it->second.window_start = now_ms;
  }
  Guesses& g = it->second;
  // The same wrong target again (a Join pressed again, a drop's tries, a re-sent ask) counts once: the answer it had.
  if (const auto seen = std::find(g.wrong.begin(), g.wrong.end(), key); seen != g.wrong.end()) {
    ++stats_.lookups_repeat;
    if (static_cast<std::size_t>(seen - g.wrong.begin()) < limit) return LookupResult::kUnknown;
    ++stats_.lookups_limited;
    return LookupResult::kSlowDown;
  }
  g.wrong.push_back(key);
  const std::string guest = "a guest from " + address_text(address);
  const std::string minutes = std::to_string(config_.window_ms / 60'000) + " minutes";
  if (g.wrong.size() <= limit) {
    ++stats_.lookups_wrong;
    say(guest + " " + asked + what + ": no host has it");
  } else {
    ++stats_.lookups_limited;
  }
  if (g.wrong.size() == shut) {
    say(guest + " is turned away until the window ends (" + std::to_string(shut) +
        " different wrong codes and room names)");
  } else if (g.wrong.size() == limit) {
    say(guest + " asked for " + std::to_string(limit) + " different wrong codes and room names in " + minutes +
        ": more wrong ones are not answered until the window ends; a right one still gets in");
  }
  return g.wrong.size() <= limit ? LookupResult::kUnknown : LookupResult::kSlowDown;
}

std::string Relay::new_code() {
  for (;;) {
    std::string code = make_code(config_.random());
    if (by_code_.find(code) == by_code_.end()) return code;
  }
}

std::vector<Outgoing> Relay::received(Endpoint from, std::span<const std::uint8_t> bytes,
                                      std::uint64_t now_ms) {
  std::vector<Outgoing> out;
  if (bytes.empty() || bytes.size() > kMaxPayloadBytes + 32) return out;
  if (has_magic(bytes)) {
    if (auto m = decode(bytes)) control(from, *m, now_ms, out);
    return out;
  }
  from_guest(from, bytes, now_ms, out);
  return out;
}

std::map<std::uint64_t, Relay::Session>::iterator Relay::open_session(Endpoint from, const Message& m,
                                                                       std::uint64_t now_ms,
                                                                       std::vector<Outgoing>& out) {
  auto refuse = [&](Refusal why) {
    ++stats_.hosts_refused;
    Message r;
    r.kind = Kind::kRefused;
    r.token = m.token;
    r.status = static_cast<std::uint8_t>(why);
    out.push_back({from, encode(r)});
    return sessions_.end();
  };
  auto it = sessions_.find(m.token);
  if (it == sessions_.end()) {
    if (!config_.host_key.empty() && m.key != config_.host_key) return refuse(Refusal::kWrongKey);
    if (sessions_.size() >= config_.max_sessions) return refuse(Refusal::kFull);
    std::size_t same_address = 0;
    for (const auto& [token, s] : sessions_) same_address += s.link.host == from.host ? 1u : 0u;
    if (same_address >= config_.max_sessions_per_address) return refuse(Refusal::kTooMany);
    if (over_limit(registers_, from.host, config_.registers_per_window, now_ms, true)) {
      return refuse(Refusal::kSlowDown);
    }
    Session s;
    s.token = m.token;
    s.code = new_code();
    s.link = from;
    s.last_ms = now_ms;
    by_code_[s.code] = s.token;
    it = sessions_.emplace(s.token, std::move(s)).first;
    ++stats_.hosts_registered;
    say("host " + address_text(from.host) + " registered, join code " + show_code(it->second.code) + " (" +
        std::to_string(sessions_.size()) + " host(s) now)");
  }
  it->second.link = from;
  it->second.last_ms = now_ms;
  return it;
}

LookupResult Relay::let_in(Endpoint from, std::optional<std::uint64_t> token, const std::string& what,
                           std::uint64_t key, std::uint64_t now_ms) {
  // The wrong-lookup window judges the answer, not the ask (design-relay-lockout-shared-address-0145, judge_lookup).
  bool over = false;
  if (const LookupResult judged = judge_lookup(from.host, token.has_value(), key, what, "asked for ", now_ms, over);
      judged != LookupResult::kOk) {
    return judged;
  }
  Session& s = sessions_.at(*token);
  const bool known = s.guests.find(from.host) != s.guests.end();
  // fix-net-silent-drops-0143: a host with max_flows_per_session flows takes no new one (from_guest): the guest hears
  // kFull now, not a time-out after kOk.
  if (s.flows.size() >= config_.max_flows_per_session) {
    ++stats_.lookups_full;
    say("a guest from " + address_text(from.host) + " asked for " + what + ": that host has " +
        std::to_string(s.flows.size()) + " guest flows already (the most it takes)");
    return LookupResult::kFull;
  }
  if (!known && s.guests.size() >= config_.max_guest_addresses) {
    ++stats_.lookups_full;
    say("a guest from " + address_text(from.host) + " asked for " + what + ": that host has " +
        std::to_string(s.guests.size()) + " guest addresses already (the most it takes)");
    return LookupResult::kFull;
  }
  // design-bot-flood-0144 A: no place for one more connection from this address (from_guest would not take it).
  if (!is_home_address(from.host) &&
      (most_live_flows(s, from.host, now_ms) ||
       over_limit(new_flows_, from.host, config_.new_flows_per_window, now_ms, false, config_.new_flow_window_ms))) {
    ++stats_.lookups_full;
    refuse_flow(s, from.host, now_ms);
    return LookupResult::kFull;
  }
  if (over) {
    ++stats_.lookups_ok_over_limit;
    say("a guest from " + address_text(from.host) + " used " + what + " while over the limit of wrong codes");
  } else if (!known) {
    say("a guest from " + address_text(from.host) + " used " + what);
  }
  s.guests[from.host] = now_ms;
  guest_session_[from.host] = s.token;
  ++stats_.lookups_ok;
  return LookupResult::kOk;
}

void Relay::control(Endpoint from, const Message& m, std::uint64_t now_ms,
                    std::vector<Outgoing>& out) {
  auto reply = [&](Message answer) { out.push_back({from, encode(answer)}); };
  auto refuse = [&](Refusal why) {
    Message r;
    r.kind = Kind::kRefused;
    r.token = m.token;
    r.status = static_cast<std::uint8_t>(why);
    reply(r);
  };
  switch (m.kind) {
    case Kind::kRegister: {
      auto it = open_session(from, m, now_ms, out);
      if (it == sessions_.end()) return;
      Message ok;
      ok.kind = Kind::kRegistered;
      ok.token = m.token;
      ok.code = it->second.code;
      return reply(ok);
    }
    case Kind::kRegisterName: {
      const auto room = normalize_room(m.name);
      if (!room) {
        ++stats_.hosts_refused;
        return refuse(Refusal::kBadName);
      }
      const std::string key = room_key(*room);
      if (auto held = by_room_.find(key); held != by_room_.end() && held->second != m.token) {
        ++stats_.rooms_taken;
        return refuse(Refusal::kNameTaken);
      }
      auto it = open_session(from, m, now_ms, out);
      if (it == sessions_.end()) return;
      Session& s = it->second;
      if (room_key(s.room) != key) {
        if (!s.room.empty()) by_room_.erase(room_key(s.room));
        by_room_[key] = s.token;
        s.room = *room;
        s.proof.reset();  // (a proof is for one room)
        s.tag.clear();    // (so is a tag)
        say("host " + address_text(from.host) + " holds room \"" + s.room + "\" (" +
            std::to_string(by_room_.size()) + " room(s) now)");
      }
      Message ok;
      ok.kind = Kind::kRegisteredName;
      ok.token = m.token;
      ok.code = s.code;
      ok.name = s.room;
      return reply(ok);
    }
    case Kind::kKeepalive:
    case Kind::kLinkData:
    case Kind::kLinkClose:
    case Kind::kBye: {
      auto it = sessions_.find(m.token);
      if (it == sessions_.end()) {
        if (m.kind != Kind::kBye) refuse(Refusal::kUnknownSession);
        return;
      }
      Session& s = it->second;
      // The host's address may change under it (its router renumbers ports);
      // the token is what says it is the same host.
      s.link = from;
      s.last_ms = now_ms;
      if (m.kind == Kind::kKeepalive) {
        Message ok;
        ok.kind = Kind::kRegistered;
        ok.token = m.token;
        ok.code = s.code;
        return reply(ok);
      }
      if (m.kind == Kind::kBye) return remove_session(it, "stopped");
      auto flow = s.flows.find(m.flow);
      if (flow == s.flows.end()) {
        if (m.kind == Kind::kLinkData) {
          Message gone;
          gone.kind = Kind::kRelayClose;
          gone.flow = m.flow;
          reply(gone);
        }
        return;
      }
      if (m.kind == Kind::kLinkClose) return remove_flow(s, m.flow);
      ++stats_.to_guest;
      out.push_back({flow->second.guest, m.payload});
      return;
    }
    case Kind::kListRoom: {
      // Over the limit: not taken and not answered (its host's link sends it again with its next keepalive).
      if (over_limit(listings_, from.host, config_.listings_per_window, now_ms, true, config_.list_window_ms)) {
        ++stats_.listings_limited;
        return;
      }
      auto it = sessions_.find(m.token);
      if (it == sessions_.end()) return refuse(Refusal::kUnknownSession);
      Session& s = it->second;
      s.link = from;
      s.last_ms = now_ms;
      // Only a room is listed: a join code alone is not for everyone to see.
      const bool list_it = m.listed && !s.room.empty();
      if (list_it && !s.listed &&
          over_limit(new_listings_, from.host, config_.new_listings_per_window, now_ms, true)) {
        ++stats_.listings_limited;
        return;  // (it stays off the list until the window is over)
      }
      if (list_it && !s.listed) {
        s.listed_since = ++list_order_;
        say("host " + address_text(from.host) + " lists room \"" + s.room + "\" (" + std::to_string(listed() + 1) +
            " listed now)");
      } else if (!list_it && s.listed) {
        say("host " + address_text(from.host) + " took room \"" + s.room + "\" off the list");
      }
      s.listed = list_it;
      if (list_it) {
        s.listing = m.entry;
        s.listing.room = s.room;
        s.listing.password = true;  // (every session has one: docs/protocol.md)
      }
      return;
    }
    case Kind::kListRooms: {
      if (over_limit(lists_, from.host, config_.lists_per_window, now_ms, true, config_.list_window_ms)) {
        ++stats_.lists_limited;
        return;  // (no answer: an answer would be more bytes toward a sender that may be forged)
      }
      ++stats_.lists_answered;
      return reply(list_page(m.start));
    }
    case Kind::kListProofs: {
      if (over_limit(proof_lists_, from.host, config_.lists_per_window, now_ms, true, config_.list_window_ms)) {
        ++stats_.lists_limited;
        return;  // (as kListRooms)
      }
      ++stats_.proofs_answered;
      return reply(proofs_page());
    }
    case Kind::kListTags: {
      if (over_limit(tag_lists_, from.host, config_.lists_per_window, now_ms, true, config_.list_window_ms)) {
        ++stats_.lists_limited;
        return;  // (as kListRooms)
      }
      ++stats_.tags_answered;
      return reply(tags_page());
    }
    case Kind::kRoomTag: {
      // As kRoomProof: sent with each listing (its own count); no answer either way.
      if (over_limit(tags_in_, from.host, config_.listings_per_window, now_ms, true, config_.list_window_ms)) {
        ++stats_.listings_limited;
        return;
      }
      auto it = sessions_.find(m.token);
      if (it == sessions_.end() || it->second.room.empty()) return;
      it->second.tag = m.tag.tag;
      ++stats_.tags_kept;
      return;
    }
    case Kind::kRoomProof: {
      // As often as kListRoom (its host's link sends it with each listing); no answer either way.
      if (over_limit(proofs_in_, from.host, config_.listings_per_window, now_ms, true, config_.list_window_ms)) {
        ++stats_.listings_limited;
        return;
      }
      auto it = sessions_.find(m.token);
      if (it == sessions_.end() || it->second.room.empty()) return;
      Session& s = it->second;
      s.proof = m.proof;
      s.proof->room = s.room;
      ++stats_.proofs_kept;
      return;
    }
    case Kind::kDirect:
      return direct(from, m, now_ms, out);
    case Kind::kDirectReply: {
      auto it = directs_.find(m.ticket);
      // Only the host it was passed to answers it (its token); a stray or late reply is dropped.
      if (it == directs_.end() || it->second.token != m.token) return;
      auto session = sessions_.find(m.token);
      if (session == sessions_.end()) return;
      session->second.link = from;
      session->second.last_ms = now_ms;
      Message found;
      found.kind = Kind::kDirectFound;
      found.status = static_cast<std::uint8_t>(LookupResult::kOk);
      found.ip = m.ip;
      found.port = m.ip == 0 ? 0 : m.port;
      out.push_back({it->second.guest, encode(found)});
      ++stats_.directs_answered;
      directs_.erase(it);
      return;
    }
    case Kind::kLookup:
    case Kind::kLookupName: {
      std::string what;
      std::uint64_t key = 0;
      const std::optional<std::uint64_t> token = target(m, what, key);
      Message found;
      found.kind = Kind::kFound;
      found.status = static_cast<std::uint8_t>(let_in(from, token, what, key, now_ms));
      return reply(found);
    }
    default:
      return;  // relay -> host or guest messages: not for us
  }
}

std::optional<std::uint64_t> Relay::target(const Message& m, std::string& what, std::uint64_t& key) const {
  std::optional<std::uint64_t> token;
  if (!m.code.empty()) {
    key = target_hash('c', m.code);
    if (auto code = by_code_.find(m.code); code != by_code_.end()) token = code->second;
    // (the code only when it is right: a wrong one may be a letter off a real one)
    what = token ? "join code " + show_code(m.code) : std::string("a join code");
  } else if (auto room = normalize_room(m.name)) {
    key = target_hash('r', room_key(*room));
    if (auto held = by_room_.find(room_key(*room)); held != by_room_.end()) token = held->second;
    what = "room \"" + *room + "\"";
  } else {
    key = target_hash('n', m.name);
    what = "a room name the relay does not take";
  }
  return token;
}

void Relay::direct(Endpoint from, const Message& m, std::uint64_t now_ms, std::vector<Outgoing>& out) {
  auto answer = [&](LookupResult r) {
    Message found;
    found.kind = Kind::kDirectFound;
    found.status = static_cast<std::uint8_t>(r);
    out.push_back({from, encode(found)});
  };
  // Every kDirect counts (it makes the host's server check a signature); over the limit: no answer, as for a
  // forged sender.
  if (over_limit(directs_by_address_, from.host, config_.directs_per_window, now_ms, true)) {
    ++stats_.directs_limited;
    return;
  }
  // Wrong rooms and codes count with the lookups' (one window for guessing, judged by the answer: judge_lookup).
  std::string what;
  std::uint64_t key = 0;
  const std::optional<std::uint64_t> token = target(m, what, key);
  bool over = false;
  if (const LookupResult judged =
          judge_lookup(from.host, token.has_value(), key, what, "asked the direct way for ", now_ms, over);
      judged != LookupResult::kOk) {
    return answer(judged);
  }
  if (over) {
    ++stats_.lookups_ok_over_limit;
    say("a guest from " + address_text(from.host) + " used " + what + " the direct way while over the limit of wrong codes");
  }
  // design-room-direct-way-0144: a resend from the same guest address and port for the same host (its first ask
  // still waits: the host may not know its own address yet) keeps its ticket and is passed on again; it does not
  // take another of the host's places. (It still counted against the limits above.)
  std::uint32_t ticket = 0;
  std::size_t waiting = 0;
  for (const auto& [t, d] : directs_) {
    if (d.token != *token) continue;
    ++waiting;
    if (d.guest == from) ticket = t;
  }
  if (ticket == 0) {
    if (waiting >= config_.max_directs_per_session) {
      ++stats_.directs_limited;
      return answer(LookupResult::kFull);
    }
    do {
      ++next_ticket_;
    } while (next_ticket_ == 0 || directs_.count(next_ticket_) != 0);
    ticket = next_ticket_;
    directs_[ticket] = Direct{from, *token, now_ms};
  }
  const Session& s = sessions_.at(*token);
  Message pass;
  pass.kind = Kind::kDirectAnswer;
  pass.token = s.token;
  pass.ticket = ticket;
  pass.answer = m.answer;
  out.push_back({s.link, encode(pass)});
  ++stats_.directs_passed;
  say("a guest from " + address_text(from.host) + " asked " + what + " for the direct way");
}

bool Relay::most_live_flows(const Session& s, std::uint32_t address, std::uint64_t now_ms) const {
  if (!s.listed) return false;
  const auto live = std::count_if(s.flows.begin(), s.flows.end(), [&](const auto& f) {
    return f.second.guest.host == address && now_ms - f.second.last_ms < config_.flow_live_ms;
  });
  return static_cast<std::size_t>(live) >= config_.max_listed_flows_per_address;
}

void Relay::refuse_flow(const Session& s, std::uint32_t address, std::uint64_t now_ms) {
  ++stats_.flows_per_address_refused;
  if (over_limit(flow_refusals_, address, 1, now_ms, true, config_.new_flow_window_ms)) return;  // (said already)
  const auto flows = std::count_if(s.flows.begin(), s.flows.end(),
                                   [&](const auto& f) { return f.second.guest.host == address; });
  say("a guest from " + address_text(address) + " gets no more connections into " +
      (s.room.empty() ? std::string("a game with a join code") : "room \"" + s.room + "\"") + " for now: it has " +
      std::to_string(flows) + " there (the most from one address: " +
      std::to_string(config_.max_listed_flows_per_address) + " live into a listed room, " +
      std::to_string(config_.new_flows_per_window) + " new ones a minute)");
}

void Relay::from_guest(Endpoint from, std::span<const std::uint8_t> bytes, std::uint64_t now_ms,
                       std::vector<Outgoing>& out) {
  if (bytes.size() > kMaxPayloadBytes) return;
  Session* s = nullptr;
  std::uint16_t flow = 0;
  if (auto known = flows_by_guest_.find(from); known != flows_by_guest_.end()) {
    s = &sessions_.at(known->second.first);
    flow = known->second.second;
    // A flow that comes back after its quiet time was not counted meanwhile: it needs a free place again, or an
    // address could rest old flows, open new ones and then use them all.
    if (now_ms - s->flows[flow].last_ms >= config_.flow_live_ms && !is_home_address(from.host) &&
        most_live_flows(*s, from.host, now_ms)) {
      return refuse_flow(*s, from.host, now_ms);
    }
  } else {
    auto let_in = guest_session_.find(from.host);
    if (let_in == guest_session_.end()) {
      ++stats_.not_let_in;
      return;
    }
    s = &sessions_.at(let_in->second);
    if (s->flows.size() >= config_.max_flows_per_session) {
      // fix-net-silent-drops-0143: said once each time the host fills (was counted as "without a code").
      ++stats_.flows_full;
      if (!std::exchange(s->said_flows_full, true)) {
        say("a guest from " + address_text(from.host) + " is not let in: its host has " +
            std::to_string(s->flows.size()) + " guest flows already (the most it takes)");
      }
      return;
    }
    if (!is_home_address(from.host) &&
        (most_live_flows(*s, from.host, now_ms) ||
         over_limit(new_flows_, from.host, config_.new_flows_per_window, now_ms, true, config_.new_flow_window_ms))) {
      return refuse_flow(*s, from.host, now_ms);
    }
    s->said_flows_full = false;
    do {
      flow = s->next_flow++;
    } while (flow == 0 || s->flows.count(flow) != 0);
    s->flows[flow] = Flow{from, now_ms};
    flows_by_guest_[from] = {s->token, flow};
  }
  s->flows[flow].last_ms = now_ms;
  s->guests[from.host] = now_ms;
  Message m;
  m.kind = Kind::kRelayData;
  m.flow = flow;
  m.payload.assign(bytes.begin(), bytes.end());
  ++stats_.to_host;
  out.push_back({s->link, encode(m)});
  // fix-public-kick-ban-0144: the guest's source tag with the flow's first datagrams (after the data, so the link has
  // the flow open; repeated, since a datagram can be lost). A link before 0.15.0 drops it.
  if (Flow& f = s->flows[flow]; f.sources_sent < kGuestSourceRepeats) {
    ++f.sources_sent;
    Message tag;
    tag.kind = Kind::kGuestSource;
    tag.flow = flow;
    tag.source = source_of(from.host);
    out.push_back({s->link, encode(tag)});
  }
}

std::size_t Relay::listed() const {
  return static_cast<std::size_t>(
      std::count_if(sessions_.begin(), sessions_.end(), [](const auto& kv) { return kv.second.listed; }));
}

std::vector<RoomEntry> Relay::room_list() const {
  std::vector<const Session*> listed;
  for (const auto& [token, s] : sessions_) {
    if (s.listed && !s.room.empty()) listed.push_back(&s);
  }
  std::sort(listed.begin(), listed.end(),
            [](const Session* a, const Session* b) { return a->listed_since > b->listed_since; });
  std::vector<RoomEntry> out;
  for (const Session* s : listed) {
    if (out.size() >= kMaxListedRooms) break;
    out.push_back(s->listing);
    out.back().room = s->room;  // (the name it holds now)
  }
  return out;
}

Message Relay::list_page(std::uint8_t start) const {
  const std::vector<RoomEntry> all = room_list();
  Message page;
  page.kind = Kind::kRoomList;
  page.total = static_cast<std::uint8_t>(all.size());
  page.start = static_cast<std::uint8_t>(std::min<std::size_t>(start, all.size()));
  std::size_t bytes = kMagic.size() + 4;  // (the kind, total, start and count)
  for (std::size_t i = page.start; i < all.size(); ++i) {
    const std::size_t more = entry_bytes(all[i]);
    if (bytes + more > kMaxPayloadBytes) break;
    bytes += more;
    page.rooms.push_back(all[i]);
  }
  return page;
}

Message Relay::proofs_page() const {
  std::vector<const Session*> listed;
  for (const auto& [token, s] : sessions_) {
    if (s.listed && !s.room.empty() && s.proof && s.proof->room == s.room) listed.push_back(&s);
  }
  std::sort(listed.begin(), listed.end(),
            [](const Session* a, const Session* b) { return a->listed_since > b->listed_since; });
  Message page;
  page.kind = Kind::kRoomProofs;
  std::size_t bytes = kMagic.size() + 2;  // (the kind and the count)
  for (const Session* s : listed) {
    const std::size_t more = proof_bytes(*s->proof);
    if (bytes + more > kMaxPayloadBytes || page.proofs.size() >= kMaxListedRooms) break;
    bytes += more;
    page.proofs.push_back(*s->proof);
  }
  return page;
}

Message Relay::tags_page() const {
  std::vector<const Session*> listed;
  for (const auto& [token, s] : sessions_) {
    if (s.listed && !s.room.empty() && !s.tag.empty()) listed.push_back(&s);
  }
  std::sort(listed.begin(), listed.end(),
            [](const Session* a, const Session* b) { return a->listed_since > b->listed_since; });
  Message page;
  page.kind = Kind::kRoomTags;
  std::size_t bytes = kMagic.size() + 2;  // (the kind and the count)
  for (const Session* s : listed) {
    const RoomTag t{s->room, s->tag};
    const std::size_t more = tag_bytes(t);
    if (bytes + more > kMaxPayloadBytes || page.tags.size() >= kMaxListedRooms) break;
    bytes += more;
    page.tags.push_back(t);
  }
  return page;
}

void Relay::remove_flow(Session& s, std::uint16_t flow) {
  auto it = s.flows.find(flow);
  if (it == s.flows.end()) return;
  flows_by_guest_.erase(it->second.guest);
  s.flows.erase(it);
}

void Relay::remove_session(std::map<std::uint64_t, Session>::iterator it, const char* why) {
  Session& s = it->second;
  for (const auto& [flow, f] : s.flows) flows_by_guest_.erase(f.guest);
  for (const auto& [address, last] : s.guests) {
    auto g = guest_session_.find(address);
    if (g != guest_session_.end() && g->second == s.token) guest_session_.erase(g);
  }
  std::erase_if(directs_, [&](const auto& d) { return d.second.token == s.token; });
  by_code_.erase(s.code);
  if (!s.room.empty()) by_room_.erase(room_key(s.room));  // (and off the room list: it goes with the session)
  say("host " + address_text(s.link.host) + " (join code " + show_code(s.code) +
      (s.room.empty() ? std::string() : ", room \"" + s.room + "\"") + ") " + why + "; " +
      std::to_string(sessions_.size() - 1) + " host(s) now");
  sessions_.erase(it);
}

std::vector<Outgoing> Relay::tick(std::uint64_t now_ms) {
  std::vector<Outgoing> out;
  for (auto it = sessions_.begin(); it != sessions_.end();) {
    auto next = std::next(it);
    Session& s = it->second;
    if (now_ms - s.last_ms >= config_.session_timeout_ms) {
      remove_session(it, "went quiet");
      it = next;
      continue;
    }
    for (auto f = s.flows.begin(); f != s.flows.end();) {
      auto fn = std::next(f);
      if (now_ms - f->second.last_ms >= config_.flow_idle_ms) {
        Message gone;
        gone.kind = Kind::kRelayClose;
        gone.flow = f->first;
        out.push_back({s.link, encode(gone)});
        flows_by_guest_.erase(f->second.guest);
        s.flows.erase(f);
      }
      f = fn;
    }
    for (auto g = s.guests.begin(); g != s.guests.end();) {
      auto gn = std::next(g);
      if (now_ms - g->second >= config_.guest_idle_ms) {
        auto owner = guest_session_.find(g->first);
        if (owner != guest_session_.end() && owner->second == s.token) guest_session_.erase(owner);
        s.guests.erase(g);
      }
      g = gn;
    }
    it = next;
  }
  // An answer code its host did not reply to in time (an older host link, or a lost datagram): the guest's own wait
  // ends too, and it goes through the relay.
  std::erase_if(directs_, [&](const auto& d) { return now_ms - d.second.since_ms >= config_.direct_wait_ms; });
  // (the room list's asks and listings have a window of their own: a forged sender's addresses must not pile up
  // either)
  std::erase_if(lookups_, [&](const auto& g) { return now_ms - g.second.window_start >= config_.window_ms; });
  for (auto [table, window] : {std::pair{&registers_, config_.window_ms},
                               std::pair{&new_listings_, config_.window_ms}, std::pair{&lists_, config_.list_window_ms},
                               std::pair{&listings_, config_.list_window_ms},
                               std::pair{&directs_by_address_, config_.window_ms},
                               std::pair{&new_flows_, config_.new_flow_window_ms},
                               std::pair{&flow_refusals_, config_.new_flow_window_ms},
                               std::pair{&proof_lists_, config_.list_window_ms},
                               std::pair{&tag_lists_, config_.list_window_ms},
                               std::pair{&proofs_in_, config_.list_window_ms},
                               std::pair{&tags_in_, config_.list_window_ms}}) {
    for (auto t = table->begin(); t != table->end();) {
      if (now_ms - t->second.window_start >= window) {
        t = table->erase(t);
      } else {
        ++t;
      }
    }
  }
  return out;
}

RelayServer::RelayServer(std::uint16_t port, std::optional<std::uint32_t> bind, RelayConfig config)
    : port_(port), bind_(bind), relay_(std::move(config)) {
  start_ms_ = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                             std::chrono::steady_clock::now().time_since_epoch())
                                             .count());
}

RelayServer::~RelayServer() {
  if (socket_ != ENET_SOCKET_NULL) enet_socket_destroy(socket_);
}

std::uint64_t RelayServer::now_ms() const {
  const auto ms = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                 std::chrono::steady_clock::now().time_since_epoch())
                                                 .count());
  return ms - start_ms_;
}

bool RelayServer::start() {
  if (socket_ != ENET_SOCKET_NULL) return true;
  socket_ = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
  if (socket_ == ENET_SOCKET_NULL) return false;
  if (bind_socket(socket_, bind_, port_) != 0) {
    enet_socket_destroy(socket_);
    socket_ = ENET_SOCKET_NULL;
    return false;
  }
  enet_socket_set_option(socket_, ENET_SOCKOPT_NONBLOCK, 1);
  enet_socket_set_option(socket_, ENET_SOCKOPT_RCVBUF, 1 << 20);
  enet_socket_set_option(socket_, ENET_SOCKOPT_SNDBUF, 1 << 20);
  return true;
}

std::uint16_t RelayServer::port() const {
  if (socket_ == ENET_SOCKET_NULL) return 0;
  ENetAddress bound{};
  if (enet_socket_get_address(socket_, &bound) != 0) return 0;
  return bound.port;
}

void RelayServer::send(const Outgoing& out) {
  ENetAddress to{};
  to.host = out.to.host;
  to.port = out.to.port;
  ENetBuffer buffer;
  buffer.data = const_cast<std::uint8_t*>(out.bytes.data());
  buffer.dataLength = out.bytes.size();
  enet_socket_send(socket_, &to, &buffer, 1);
}

void RelayServer::service(std::uint32_t timeout_ms) {
  if (socket_ == ENET_SOCKET_NULL) return;
  enet_uint32 wait = ENET_SOCKET_WAIT_RECEIVE;
  enet_socket_wait(socket_, &wait, timeout_ms);
  std::uint8_t data[2048];
  // A bounded number per round, so the tick still runs under a flood.
  for (int i = 0; i < 4096; ++i) {
    ENetAddress from{};
    ENetBuffer buffer;
    buffer.data = data;
    buffer.dataLength = sizeof data;
    const int got = enet_socket_receive(socket_, &from, &buffer, 1);
    if (got == 0) break;
    if (got < 0) continue;  // too long, or a reset from an old guest port
    for (const Outgoing& out : relay_.received(Endpoint{from.host, from.port},
                                               std::span<const std::uint8_t>(data, static_cast<std::size_t>(got)),
                                               now_ms())) {
      send(out);
    }
  }
  const std::uint64_t now = now_ms();
  if (now - last_tick_ms_ >= 1000) {
    last_tick_ms_ = now;
    for (const Outgoing& out : relay_.tick(now)) send(out);
  }
}

}  // namespace coop::server::relay
