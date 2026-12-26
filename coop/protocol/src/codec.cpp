#include "coop/protocol/codec.hpp"
#include "coop/protocol/difficulty.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <span>
#include <string>
#include <type_traits>
#include <utility>

namespace coop::protocol {

namespace {

constexpr std::size_t kMaxU16 = std::numeric_limits<std::uint16_t>::max();

// ---------------------------------------------------------------- strings

// Control characters: C0 (U+0000 to U+001F), DEL and C1 (U+0080 to U+009F).
// No string field has a use for them, and a nickname or chat line with a NUL,
// a newline or a terminal escape in it could cut or forge what others see.
bool is_control(std::uint32_t cp) { return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F); }

enum class Utf8 { ok, bad, control };

// Counts the code points of `s` into `count`. Bad UTF-8 (overlong forms,
// surrogates, values past U+10FFFF) and control characters are refused.
Utf8 utf8_length(std::string_view s, std::size_t& count) {
  count = 0;
  std::size_t i = 0;
  while (i < s.size()) {
    const auto c = static_cast<unsigned char>(s[i]);
    std::size_t extra = 0;
    std::uint32_t cp = 0;
    std::uint32_t min = 0;
    if (c < 0x80) {
      extra = 0;
      cp = c;
    } else if ((c & 0xE0u) == 0xC0u) {
      extra = 1;
      cp = c & 0x1Fu;
      min = 0x80;
    } else if ((c & 0xF0u) == 0xE0u) {
      extra = 2;
      cp = c & 0x0Fu;
      min = 0x800;
    } else if ((c & 0xF8u) == 0xF0u) {
      extra = 3;
      cp = c & 0x07u;
      min = 0x10000;
    } else {
      return Utf8::bad;
    }
    if (extra > s.size() - i - 1) return Utf8::bad;
    for (std::size_t k = 1; k <= extra; ++k) {
      const auto cc = static_cast<unsigned char>(s[i + k]);
      if ((cc & 0xC0u) != 0x80u) return Utf8::bad;
      cp = (cp << 6) | (cc & 0x3Fu);
    }
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
      return Utf8::bad;
    }
    if (is_control(cp)) return Utf8::control;
    i += extra + 1;
    ++count;
  }
  return Utf8::ok;
}

Error check_string(std::string_view s, std::size_t max_chars) {
  if (s.size() > max_chars * 4) return Error::string_too_long;
  std::size_t chars = 0;
  switch (utf8_length(s, chars)) {
    case Utf8::ok: break;
    case Utf8::bad: return Error::bad_utf8;
    case Utf8::control: return Error::bad_value;
  }
  if (chars > max_chars) return Error::string_too_long;
  return Error::none;
}

bool valid_player(std::uint8_t n) { return n >= 1 && n <= kMaxPlayers; }
bool valid_player_or_self(std::uint8_t n) { return n <= kMaxPlayers; }

template <std::size_t N>
bool all_finite(const std::array<float, N>& v) {
  for (float f : v) {
    if (!std::isfinite(f)) return false;
  }
  return true;
}

// ---------------------------------------------------------------- writer

class Writer {
 public:
  explicit Writer(std::vector<std::uint8_t>& out) : out_(out) {}

  void u8(std::uint8_t v) { out_.push_back(v); }
  void u16(std::uint16_t v) {
    out_.push_back(static_cast<std::uint8_t>(v));
    out_.push_back(static_cast<std::uint8_t>(v >> 8));
  }
  void u32(std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out_.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
  }
  void u64(std::uint64_t v) {
    for (int i = 0; i < 8; ++i) out_.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
  }
  void f32(float v) { u32(std::bit_cast<std::uint32_t>(v)); }
  void bytes(const void* data, std::size_t n) {
    const auto* p = static_cast<const std::uint8_t*>(data);
    out_.insert(out_.end(), p, p + n);
  }

  // Caller has checked the string with check_string, so it fits a u16.
  void str(std::string_view s) {
    u16(static_cast<std::uint16_t>(s.size()));
    bytes(s.data(), s.size());
  }

  // Reserves a u16 length and returns where it is; finish_length fills it with
  // the number of bytes written since. False when that does not fit a u16.
  std::size_t begin_length() {
    const std::size_t at = out_.size();
    u16(0);
    return at;
  }
  bool finish_length(std::size_t at) {
    const std::size_t n = out_.size() - at - 2;
    if (n > kMaxU16) return false;
    out_[at] = static_cast<std::uint8_t>(n);
    out_[at + 1] = static_cast<std::uint8_t>(n >> 8);
    return true;
  }

 private:
  std::vector<std::uint8_t>& out_;
};

// ---------------------------------------------------------------- reader

class Reader {
 public:
  explicit Reader(std::span<const std::uint8_t> data) : data_(data) {}

  std::size_t left() const { return data_.size() - pos_; }

  bool u8(std::uint8_t& v) {
    if (left() < 1) return false;
    v = data_[pos_++];
    return true;
  }
  bool u16(std::uint16_t& v) {
    if (left() < 2) return false;
    v = static_cast<std::uint16_t>(data_[pos_] | (data_[pos_ + 1] << 8));
    pos_ += 2;
    return true;
  }
  bool u32(std::uint32_t& v) {
    if (left() < 4) return false;
    v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(data_[pos_ + i]) << (8 * i);
    pos_ += 4;
    return true;
  }
  bool u64(std::uint64_t& v) {
    if (left() < 8) return false;
    v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(data_[pos_ + i]) << (8 * i);
    pos_ += 8;
    return true;
  }
  bool f32(float& v) {
    std::uint32_t bits = 0;
    if (!u32(bits)) return false;
    v = std::bit_cast<float>(bits);
    return true;
  }

  // A sub-reader over the next `n` bytes, which this reader skips.
  bool take(std::size_t n, std::span<const std::uint8_t>& part) {
    if (left() < n) return false;
    part = data_.subspan(pos_, n);
    pos_ += n;
    return true;
  }

  Error str(std::string& s, std::size_t max_chars) {
    std::uint16_t n = 0;
    if (!u16(n)) return Error::truncated;
    if (n > left()) return Error::bad_length;
    if (n > max_chars * 4) return Error::string_too_long;
    s.assign(reinterpret_cast<const char*>(data_.data() + pos_), n);
    pos_ += n;
    return check_string(s, max_chars);
  }

 private:
  std::span<const std::uint8_t> data_;
  std::size_t pos_ = 0;
};

#define COOP_TRY(expr)                    \
  do {                                    \
    const Error coop_err_ = (expr);       \
    if (coop_err_ != Error::none) return coop_err_; \
  } while (false)

#define COOP_READ(call)                        \
  do {                                         \
    if (!(call)) return Error::truncated;      \
  } while (false)

// ---------------------------------------------------------------- bodies: encode

bool valid_mod_id(std::string_view id);
bool valid_mod_key(std::string_view key);

// Seed gate: HELLO's and REFUSED's seed entries: u8 count (0 to kMaxHelloSeeds), then per seed str id
// (a mod id), 16 bytes hash. No version (ModEntry::version must be empty), no id twice.
Error check_seeds(const std::vector<ModEntry>& seeds, bool hashed) {
  if (seeds.size() > kMaxHelloSeeds) return Error::bad_value;
  for (std::size_t i = 0; i < seeds.size(); ++i) {
    if (!valid_mod_id(seeds[i].id) || !seeds[i].version.empty()) return Error::bad_value;
    if (hashed && seeds[i].hash == ModHash{}) return Error::bad_value;
    for (std::size_t j = 0; j < i; ++j) {
      if (seeds[j].id == seeds[i].id) return Error::bad_value;
    }
  }
  return Error::none;
}

void write_seeds(Writer& w, const std::vector<ModEntry>& seeds) {
  w.u8(static_cast<std::uint8_t>(seeds.size()));
  for (const ModEntry& e : seeds) {
    w.str(e.id);
    w.bytes(e.hash.data(), e.hash.size());
  }
}

Error read_seeds(Reader& r, std::vector<ModEntry>& seeds, bool hashed) {
  std::uint8_t count = 0;
  COOP_READ(r.u8(count));
  if (count > kMaxHelloSeeds) return Error::bad_value;
  seeds.assign(count, ModEntry{});
  for (ModEntry& e : seeds) {
    COOP_TRY(r.str(e.id, kMaxModIdChars));
    std::span<const std::uint8_t> hash;
    COOP_READ(r.take(e.hash.size(), hash));
    std::copy(hash.begin(), hash.end(), e.hash.begin());
  }
  return check_seeds(seeds, hashed);
}

// HELLO's and REFUSED's enemy files (protocol 31): u8 has (0 or 1), then only with 1: built (32), extra (32), u8 bits.
constexpr std::uint8_t kEnemyBits = EnemyFiles::kCustom | EnemyFiles::kEnhanced | EnemyFiles::kExtra;

Error write_enemies(Writer& w, const std::optional<EnemyFiles>& e) {
  w.u8(e ? 1 : 0);
  if (!e) return Error::none;
  if ((e->bits & ~kEnemyBits) != 0) return Error::bad_value;
  w.bytes(e->built.data(), e->built.size());
  w.bytes(e->extra.data(), e->extra.size());
  w.u8(e->bits);
  return Error::none;
}

Error read_enemies(Reader& r, std::optional<EnemyFiles>& out) {
  out.reset();
  std::uint8_t has = 0;
  COOP_READ(r.u8(has));
  if (has > 1) return Error::bad_value;
  if (has == 0) return Error::none;
  EnemyFiles& e = out.emplace();
  for (EnemyFiles::Digest* digest : {&e.built, &e.extra}) {
    std::span<const std::uint8_t> bytes;
    COOP_READ(r.take(digest->size(), bytes));
    std::copy(bytes.begin(), bytes.end(), digest->begin());
  }
  COOP_READ(r.u8(e.bits));
  return (e.bits & ~kEnemyBits) == 0 ? Error::none : Error::bad_value;
}

Error encode_body(const Hello& m, Writer& w) {
  COOP_TRY(check_string(m.build_id, kMaxBuildIdChars));
  COOP_TRY(check_string(m.game_build_id, kMaxGameBuildIdChars));
  COOP_TRY(check_string(m.game_version, kMaxGameVersionChars));
  COOP_TRY(check_string(m.nickname, kMaxNicknameChars));
  if (m.nickname.empty()) return Error::bad_value;
  w.u16(m.protocol_version);
  w.str(m.build_id);
  w.str(m.game_build_id);
  w.str(m.game_version);
  w.str(m.nickname);
  COOP_TRY(check_seeds(m.seeds, /*hashed=*/true));
  write_seeds(w, m.seeds);
  COOP_TRY(write_enemies(w, m.enemies));
  if (m.key_share) w.bytes(m.key_share->data(), m.key_share->size());
  if (m.previous_number) {
    if (!valid_player(*m.previous_number)) return Error::bad_value;
    w.u8(*m.previous_number);
  }
  return Error::none;
}

Error encode_body(const Welcome& m, Writer& w) {
  if (!valid_player(m.player_number)) return Error::bad_value;
  if (m.tick_rate == 0) return Error::bad_value;
  if (m.players.size() > kMaxPlayers) return Error::bad_value;
  std::uint32_t taken = 1u << m.player_number;
  for (const auto& p : m.players) {
    if (!valid_player(p.number) || (taken & (1u << p.number))) return Error::bad_value;
    taken |= 1u << p.number;
    COOP_TRY(check_string(p.nickname, kMaxNicknameChars));
    if (p.nickname.empty()) return Error::bad_value;
  }
  w.u8(m.player_number);
  w.u64(m.server_time_us);
  w.u16(m.tick_rate);
  w.u8(static_cast<std::uint8_t>(m.players.size()));
  for (const auto& p : m.players) {
    w.u8(p.number);
    w.str(p.nickname);
  }
  return Error::none;
}

// MOD_SETTINGS' and REFUSED's mod settings: valid ids and keys, a mod id and key once, each value at most
// kMaxModSettingValueChars and all values together at most kMaxModSettingValuesBytes (protocol 20, row 447).
Error check_mod_setting_values(const std::vector<ModSetting>& settings) {
  std::size_t bytes = 0;
  for (std::size_t i = 0; i < settings.size(); ++i) {
    const ModSetting& s = settings[i];
    if (!valid_mod_id(s.mod_id) || !valid_mod_key(s.key)) return Error::bad_value;
    COOP_TRY(check_string(s.value, kMaxModSettingValueChars));
    bytes += s.value.size();
    if (bytes > kMaxModSettingValuesBytes) return Error::string_too_long;
    for (std::size_t j = 0; j < i; ++j) {
      if (settings[j].mod_id == s.mod_id && settings[j].key == s.key) return Error::bad_value;
    }
  }
  return Error::none;
}

// REFUSED: u8 reason; with wrong_world (and only then) the host's world: u8 mismatch (1 to 4), str host name, str host
// release, the host's seeds (as HELLO's, hashes may be zero), u8 count and per randomizer setting str mod id, str key,
// str value; then the host's enemy files (as HELLO's).
Error check_join_world(const JoinWorld& w) {
  const auto mismatch = static_cast<std::uint8_t>(w.mismatch);
  if (mismatch < 1 || mismatch > 4) return Error::bad_value;
  COOP_TRY(check_string(w.host_name, kMaxNicknameChars));
  if (w.host_name.empty()) return Error::bad_value;
  COOP_TRY(check_string(w.host_release, kMaxBuildIdChars));
  COOP_TRY(check_seeds(w.host_seeds, /*hashed=*/false));
  if (w.rando.size() > kMaxModSettingEntries) return Error::bad_value;
  return check_mod_setting_values(w.rando);
}

Error encode_body(const Refused& m, Writer& w) {
  if (m.world.has_value() != (m.reason == RefuseReason::wrong_world)) return Error::bad_value;
  w.u8(static_cast<std::uint8_t>(m.reason));
  if (m.world) {
    COOP_TRY(check_join_world(*m.world));
    w.u8(static_cast<std::uint8_t>(m.world->mismatch));
    w.str(m.world->host_name);
    w.str(m.world->host_release);
    write_seeds(w, m.world->host_seeds);
    w.u8(static_cast<std::uint8_t>(m.world->rando.size()));
    for (const ModSetting& s : m.world->rando) {
      w.str(s.mod_id);
      w.str(s.key);
      w.str(s.value);
    }
    COOP_TRY(write_enemies(w, m.world->host_enemies));
  }
  return Error::none;
}

Error encode_body(const JoinChallenge& m, Writer& w) {
  w.bytes(m.nonce.data(), m.nonce.size());
  if (m.key_share) w.bytes(m.key_share->data(), m.key_share->size());
  return Error::none;
}

Error encode_body(const JoinProof& m, Writer& w) {
  w.bytes(m.proof.data(), m.proof.size());
  if (m.player_key) w.bytes(m.player_key->data(), m.player_key->size());
  return Error::none;
}

Error encode_body(const RejoinToken& m, Writer& w) {
  w.bytes(m.token.data(), m.token.size());
  return Error::none;
}

Error encode_body(const RejoinClaim& m, Writer& w) {
  w.bytes(m.token.data(), m.token.size());
  return Error::none;
}

Error encode_body(const PlayerJoined& m, Writer& w) {
  if (!valid_player(m.player_number)) return Error::bad_value;
  COOP_TRY(check_string(m.nickname, kMaxNicknameChars));
  if (m.nickname.empty()) return Error::bad_value;
  w.u8(m.player_number);
  w.str(m.nickname);
  return Error::none;
}

// PLAYER_NAME: u8 player, nickname (1 to kMaxNicknameChars).
Error encode_body(const PlayerName& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_string(m.nickname, kMaxNicknameChars));
  if (m.nickname.empty()) return Error::bad_value;
  w.u8(m.player_number);
  w.str(m.nickname);
  return Error::none;
}

Error encode_body(const PlayerLeft& m, Writer& w) {
  if (!valid_player(m.player_number)) return Error::bad_value;
  w.u8(m.player_number);
  w.u8(static_cast<std::uint8_t>(m.reason));
  return Error::none;
}

Error encode_body(const Ping& m, Writer& w) {
  w.u64(m.sender_time_us);
  return Error::none;
}

Error encode_body(const Pong& m, Writer& w) {
  w.u64(m.ping_sender_time_us);
  w.u64(m.receiver_time_us);
  return Error::none;
}

Error encode_body(const PlayerStatus& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  w.u8(m.player_number);
  w.u8(m.flags);
  return Error::none;
}

Error check_player_life(const PlayerLife& m) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  if (m.max_life > kMaxLifeQuarters || m.life > kMaxLifeQuarters) return Error::bad_value;
  return Error::none;
}

Error encode_body(const PlayerLife& m, Writer& w) {
  COOP_TRY(check_player_life(m));
  w.u8(m.player_number);
  w.u16(m.life);
  w.u16(m.max_life);
  return Error::none;
}

Error check_player_ride(const PlayerRide& m) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  if ((m.flags & ~(kRideRiding | kRideFree)) != 0) return Error::bad_value;
  const bool unridden = (m.flags & kRideFree) != 0;
  if (unridden && (m.flags & kRideRiding) != 0) return Error::bad_value;  // ridden or free, never both
  COOP_TRY(check_string(m.horse, kMaxRideHorseChars));
  if (m.flags != 0 && m.horse.empty()) return Error::bad_value;
  if (!all_finite(m.offset) || !all_finite(m.rotation) || !all_finite(m.place)) return Error::bad_value;
  for (float f : m.offset) {
    if (std::fabs(f) > kMaxRideOffset || (unridden && f != 0.0f)) return Error::bad_value;
  }
  for (float f : m.place) {
    if (std::fabs(f) > kMaxRidePlace || (!unridden && f != 0.0f)) return Error::bad_value;
  }
  if (m.animation) {
    COOP_TRY(check_string(m.animation->name, kMaxAnimationChars));
    if (!std::isfinite(m.animation->frame) || !std::isfinite(m.animation->rate)) {
      return Error::bad_value;
    }
  }
  return Error::none;
}

// u8 player, u8 flags, horse name, offset 3 x f32, rotation 4 x f32, u8 1 when an
// animation follows (name, f32 frame, f32 rate), else 0; with kRideFree, place 3 x f32.
Error encode_body(const PlayerRide& m, Writer& w) {
  COOP_TRY(check_player_ride(m));
  w.u8(m.player_number);
  w.u8(m.flags);
  w.str(m.horse);
  for (float f : m.offset) w.f32(f);
  for (float f : m.rotation) w.f32(f);
  w.u8(m.animation ? 1 : 0);
  if (m.animation) {
    w.str(m.animation->name);
    w.f32(m.animation->frame);
    w.f32(m.animation->rate);
  }
  if ((m.flags & kRideFree) != 0) {
    for (float f : m.place) w.f32(f);
  }
  return Error::none;
}

Error encode_body(const Chat& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_string(m.text, kMaxChatChars));
  w.u8(m.player_number);
  w.str(m.text);
  return Error::none;
}

Error check_whisper(const Whisper& m);

// EVENT_RING: u8 player field, u8 count (1 to kMaxRingEntries), count x (u8 lane below kMaxRingEntries, u32 sent);
// each lane once.
Error check_event_ring(const EventRing& m) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  if (m.lanes.empty() || m.lanes.size() > kMaxRingEntries) return Error::bad_value;
  std::uint32_t seen = 0;
  for (const RingCount& c : m.lanes) {
    if (c.lane >= kMaxRingEntries || (seen & (1u << c.lane)) != 0) return Error::bad_value;
    seen |= 1u << c.lane;
  }
  return Error::none;
}

Error encode_body(const EventRing& m, Writer& w) {
  COOP_TRY(check_event_ring(m));
  w.u8(m.player_number);
  w.u8(static_cast<std::uint8_t>(m.lanes.size()));
  for (const RingCount& c : m.lanes) {
    w.u8(c.lane);
    w.u32(c.sent);
  }
  return Error::none;
}

// PEER_OFFER: u8 other, u16 link, u64 member, 32 bytes pair key, f32 near distance, u8 far pose step. PEER_LINK: u8
// other, u16 link, u8 up (0 or 1). PEER_END: u8 other, u16 link.
Error check_peer_offer(const PeerOffer& m) {
  if (!valid_player(m.other) || m.link == 0 || m.member == 0 || m.far_pose_every == 0) return Error::bad_value;
  if (!std::isfinite(m.near_distance) || m.near_distance < 0.0f) return Error::bad_value;
  return Error::none;
}

Error encode_body(const PeerOffer& m, Writer& w) {
  COOP_TRY(check_peer_offer(m));
  w.u8(m.other);
  w.u16(m.link);
  w.u64(m.member);
  w.bytes(m.pair_key.data(), m.pair_key.size());
  w.f32(m.near_distance);
  w.u8(m.far_pose_every);
  return Error::none;
}

Error decode_body(Reader& r, PeerOffer& m) {
  COOP_READ(r.u8(m.other));
  COOP_READ(r.u16(m.link));
  COOP_READ(r.u64(m.member));
  std::span<const std::uint8_t> key;
  COOP_READ(r.take(m.pair_key.size(), key));
  std::copy(key.begin(), key.end(), m.pair_key.begin());
  COOP_READ(r.f32(m.near_distance));
  COOP_READ(r.u8(m.far_pose_every));
  return check_peer_offer(m);
}

Error encode_body(const PeerLink& m, Writer& w) {
  if (!valid_player(m.other) || m.link == 0) return Error::bad_value;
  w.u8(m.other);
  w.u16(m.link);
  w.u8(m.up ? 1 : 0);
  if (m.poses_by_server || m.worse) w.u8(static_cast<std::uint8_t>((m.poses_by_server ? 1 : 0) | (m.worse ? 2 : 0)));
  return Error::none;
}

Error decode_body(Reader& r, PeerLink& m) {
  std::uint8_t up = 0, flags = 0;
  COOP_READ(r.u8(m.other));
  COOP_READ(r.u16(m.link));
  COOP_READ(r.u8(up));
  if (r.left() > 0) COOP_READ(r.u8(flags));   // (the flags byte: absent from a first r4 game, both false)
  if (!valid_player(m.other) || m.link == 0 || up > 1 || flags > 3 || (up == 1 && (flags & 2) != 0)) {
    return Error::bad_value;
  }
  m.up = up == 1;
  m.poses_by_server = (flags & 1) != 0;
  m.worse = (flags & 2) != 0;
  return Error::none;
}

Error encode_body(const PeerEnd& m, Writer& w) {
  if (!valid_player(m.other) || m.link == 0) return Error::bad_value;
  w.u8(m.other);
  w.u16(m.link);
  return Error::none;
}

Error decode_body(Reader& r, PeerEnd& m) {
  COOP_READ(r.u8(m.other));
  COOP_READ(r.u16(m.link));
  if (!valid_player(m.other) || m.link == 0) return Error::bad_value;
  return Error::none;
}

// STEAM_HERE: u64 member (0 = gone). STEAM_PATH: u64 host member, u32 path, 32 bytes key; member 0 = withdrawn (path
// 0 then), else path not 0.
Error encode_body(const SteamHere& m, Writer& w) {
  w.u64(m.member);
  return Error::none;
}

Error decode_body(Reader& r, SteamHere& m) {
  COOP_READ(r.u64(m.member));
  return Error::none;
}

Error check_steam_path(const SteamPath& m) {
  if ((m.member == 0) != (m.path == 0)) return Error::bad_value;
  return Error::none;
}

Error encode_body(const SteamPath& m, Writer& w) {
  COOP_TRY(check_steam_path(m));
  w.u64(m.member);
  w.u32(m.path);
  w.bytes(m.key.data(), m.key.size());
  return Error::none;
}

Error decode_body(Reader& r, SteamPath& m) {
  COOP_READ(r.u64(m.member));
  COOP_READ(r.u32(m.path));
  std::span<const std::uint8_t> key;
  COOP_READ(r.take(m.key.size(), key));
  std::copy(key.begin(), key.end(), m.key.begin());
  return check_steam_path(m);
}

Error decode_body(Reader& r, EventRing& m) {
  COOP_READ(r.u8(m.player_number));
  std::uint8_t count = 0;
  COOP_READ(r.u8(count));
  if (count == 0 || count > kMaxRingEntries) return Error::bad_value;
  m.lanes.resize(count);
  for (RingCount& c : m.lanes) {
    COOP_READ(r.u8(c.lane));
    COOP_READ(r.u32(c.sent));
  }
  return check_event_ring(m);
}

Error encode_body(const Whisper& m, Writer& w) {
  COOP_TRY(check_whisper(m));
  COOP_TRY(check_string(m.text, kMaxChatChars));
  w.u8(m.player_number);
  w.u8(m.target);
  w.str(m.text);
  return Error::none;
}

// design-enemy-status-looks P1/P2: components 34 (object) and 13 (player), StatusLook.
Error check_status(const StatusLook& s) {
  if (s.kind == status_kind::none || s.kind > status_kind::last) return Error::bad_value;
  if (s.left_ms > kMaxStatusLeftMs && s.left_ms != kStatusNoTimer) return Error::bad_value;
  return Error::none;
}
void write_status(Writer& w, const StatusLook& s) {
  w.u8(s.kind);
  w.u8(0);  // flags
  w.u16(s.left_ms);
}
// A kind this build does not know, or none, is no status (the optional is reset); flags are ignored.
Error read_status(Reader& c, std::optional<StatusLook>& out) {
  StatusLook s;
  std::uint8_t flags = 0;
  COOP_READ(c.u8(s.kind));
  COOP_READ(c.u8(flags));
  COOP_READ(c.u16(s.left_ms));
  if (s.left_ms > kMaxStatusLeftMs && s.left_ms != kStatusNoTimer) s.left_ms = kMaxStatusLeftMs;
  if (s.kind == status_kind::none || s.kind > status_kind::last) {
    out.reset();
  } else {
    out = s;
  }
  return Error::none;
}


Error encode_body(const PlayerSample& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  if (m.position && !all_finite(*m.position)) return Error::bad_value;
  if (m.velocity && !all_finite(*m.velocity)) return Error::bad_value;
  if (m.rotation && !all_finite(*m.rotation)) return Error::bad_value;
  if (m.scene) COOP_TRY(check_string(*m.scene, kMaxSceneChars));
  if (m.age && *m.age != Age::child && *m.age != Age::adult) return Error::bad_value;
  if (m.animation) {
    COOP_TRY(check_string(m.animation->name, kMaxAnimationChars));
    if (!std::isfinite(m.animation->frame) || !std::isfinite(m.animation->rate)) {
      return Error::bad_value;
    }
  }
  if (m.as_vars && (!std::isfinite(m.as_vars->left_stick_length) || !std::isfinite(m.as_vars->linear_vel_xz) ||
                    !std::isfinite(m.as_vars->xz_speed))) {
    return Error::bad_value;
  }
  if (m.as_vars && m.as_vars->move) {
    for (const float f : m.as_vars->move->f) {
      if (!std::isfinite(f)) return Error::bad_value;
    }
  }

  // build-pvp-shield-block-p1: component 12 carries only its known bits.
  if (m.guard_state && (*m.guard_state & ~kGuardStateBits) != 0) return Error::bad_value;
  if (m.status) COOP_TRY(check_status(*m.status));

  auto component = [&w](SampleComponent id, auto&& write) {
    w.u16(static_cast<std::uint16_t>(id));
    const std::size_t at = w.begin_length();
    write();
    w.finish_length(at);  // every component is far below 64 KiB
  };

  w.u8(m.player_number);
  component(SampleComponent::time, [&] {
    w.u64(m.time.server_time_us);
    w.u32(m.time.sequence);
  });
  if (m.position) component(SampleComponent::position, [&] { for (float f : *m.position) w.f32(f); });
  if (m.velocity) component(SampleComponent::velocity, [&] { for (float f : *m.velocity) w.f32(f); });
  if (m.rotation) component(SampleComponent::rotation, [&] { for (float f : *m.rotation) w.f32(f); });
  if (m.scene) component(SampleComponent::scene, [&] { w.str(*m.scene); });
  if (m.age) component(SampleComponent::age, [&] { w.u8(static_cast<std::uint8_t>(*m.age)); });
  if (m.animation) {
    component(SampleComponent::animation, [&] {
      w.str(m.animation->name);
      w.f32(m.animation->frame);
      w.f32(m.animation->rate);
    });
  }
  if (m.as_vars) {
    component(SampleComponent::as_vars, [&] {
      w.f32(m.as_vars->left_stick_length);
      w.f32(m.as_vars->linear_vel_xz);
      w.f32(m.as_vars->xz_speed);
      w.u8(m.as_vars->bits);
    });
    if (m.as_vars->ints) {
      component(SampleComponent::as_ints, [&] {
        for (const std::int32_t v : *m.as_vars->ints) w.u32(static_cast<std::uint32_t>(v));
      });
    }
    if (m.as_vars->move) {
      component(SampleComponent::as_move, [&] {
        w.u8(static_cast<std::uint8_t>(m.as_vars->move->f.size()));
        for (const float f : m.as_vars->move->f) w.f32(f);
        w.u32(m.as_vars->move->bits);
      });
    }
  }
  if (m.shield_state) component(SampleComponent::shield_state, [&] { w.u32(*m.shield_state); });
  if (m.guard_state) component(SampleComponent::guard_state, [&] { w.u8(*m.guard_state); });
  if (m.status) component(SampleComponent::status, [&] { write_status(w, *m.status); });
  return Error::none;
}

Error encode_body(const TestPayload& m, Writer& w) {
  if (m.filler.size() > kMaxU16 - 4) return Error::too_large;
  w.u32(m.sequence);
  w.bytes(m.filler.data(), m.filler.size());
  return Error::none;
}

Error check_flag(const FlagEntry& e) {
  return valid_flag(e) ? Error::none : Error::bad_value;
}

bool has_duplicate(std::span<const FlagEntry> flags) {
  std::vector<FlagKey> keys;
  keys.reserve(flags.size());
  for (const auto& e : flags) keys.push_back(e.key);
  std::sort(keys.begin(), keys.end());
  return std::adjacent_find(keys.begin(), keys.end()) != keys.end();
}

// Which lists may carry a count delta: FLAG_SET only.
enum class Deltas : bool { refused, allowed };

Error check_delta(const FlagEntry& e, Deltas deltas) {
  return e.kind == FlagKind::count_delta && deltas == Deltas::refused ? Error::bad_value
                                                                      : Error::none;
}

// The rules every flag list follows: min_count to kMaxFlagEntries entries,
// each valid, a count delta only where allowed, no key twice.
Error check_flags(const std::vector<FlagEntry>& flags, std::size_t min_count, Deltas deltas) {
  if (flags.size() > kMaxFlagEntries) return Error::too_large;
  if (flags.size() < min_count) return Error::bad_value;
  for (const auto& e : flags) {
    COOP_TRY(check_flag(e));
    COOP_TRY(check_delta(e, deltas));
  }
  if (has_duplicate(flags)) return Error::bad_value;
  return Error::none;
}

void write_flags(const std::vector<FlagEntry>& flags, Writer& w) {
  w.u16(static_cast<std::uint16_t>(flags.size()));
  for (const auto& e : flags) {
    w.u8(static_cast<std::uint8_t>(e.key.kind));
    if (e.key.kind == FlagKeyKind::key64) {
      w.u64(e.key.key);
      w.u32(e.key.table);
    } else {
      w.u32(e.key.hash);
      w.u16(e.key.index);
    }
    w.u8(static_cast<std::uint8_t>(e.kind));
    w.u32(e.value);
  }
}

Error encode_body(const JoinPartner& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  if (!valid_player(m.other_player) || m.other_player == m.player_number) {
    return Error::bad_value;
  }
  switch (m.kind) {
    case JoinKind::request:
    case JoinKind::refuse:
      if (m.target) return Error::bad_value;
      break;
    case JoinKind::accept:
      if (!m.target) return Error::bad_value;
      COOP_TRY(check_string(m.target->scene, kMaxSceneChars));
      if (m.target->scene.empty()) return Error::bad_value;
      if (!all_finite(m.target->position) || !all_finite(m.target->rotation)) {
        return Error::bad_value;
      }
      break;
    default:
      return Error::bad_value;
  }
  w.u8(m.player_number);
  w.u8(m.other_player);
  w.u16(m.request_id);
  w.u8(static_cast<std::uint8_t>(m.kind));
  if (m.kind == JoinKind::accept) {
    w.str(m.target->scene);
    for (float f : m.target->position) w.f32(f);
    for (float f : m.target->rotation) w.f32(f);
  } else if (m.kind == JoinKind::refuse) {
    w.u8(static_cast<std::uint8_t>(m.reason));
  }
  return Error::none;
}

Error encode_body(const FlagSet& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_flags(m.flags, 1, Deltas::allowed));
  w.u8(m.player_number);
  write_flags(m.flags, w);
  return Error::none;
}

Error encode_body(const FlagState& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_flags(m.flags, 1, Deltas::refused));
  w.u8(m.player_number);
  write_flags(m.flags, w);
  return Error::none;
}

Error encode_body(const FlagReset& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_flags(m.flags, 1, Deltas::refused));
  w.u8(m.player_number);
  w.u32(m.load);
  write_flags(m.flags, w);
  return Error::none;
}

Error encode_body(const FlagLoad& m, Writer& w) {
  w.u32(m.room);
  w.u32(m.load);
  return Error::none;
}

Error check_flag_delta(const FlagDelta& m) {
  if (!valid_player_or_self(m.player_number) || m.stream == 0 || m.seq == 0) return Error::bad_value;
  if (m.entry.kind != FlagKind::count_delta || m.entry.value == 0) return Error::bad_value;
  return check_flags({m.entry}, 1, Deltas::allowed);
}

Error check_flag_delta_ack(const FlagDeltaAck& m) {
  if (!valid_player(m.to_player) || m.stream == 0 || m.seq == 0) return Error::bad_value;
  if (m.entry.key.kind != FlagKeyKind::named) return Error::bad_value;
  if (m.entry.kind != FlagKind::int32 && (m.entry.kind != FlagKind::count_delta || m.entry.value != 0)) {
    return Error::bad_value;
  }
  return check_flags({m.entry}, 1, Deltas::allowed);
}

Error encode_body(const FlagDelta& m, Writer& w) {
  COOP_TRY(check_flag_delta(m));
  w.u8(m.player_number);
  w.u64(m.stream);
  w.u32(m.seq);
  w.u32(m.load);
  write_flags({m.entry}, w);
  return Error::none;
}

Error encode_body(const FlagDeltaAck& m, Writer& w) {
  COOP_TRY(check_flag_delta_ack(m));
  w.u8(m.to_player);
  w.u64(m.stream);
  w.u32(m.seq);
  write_flags({m.entry}, w);
  return Error::none;
}

Error encode_body(const SaveAsk& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  w.u8(m.player_number);
  return Error::none;
}

bool valid_save_part(const SavePart& m) {
  if (!valid_player_or_self(m.player_number) || !valid_player_or_self(m.to_player)) return false;
  if (m.reason != SaveReason::join && m.reason != SaveReason::host_load && m.reason != SaveReason::offered) return false;
  // A join answer has one asker, an offered save one host.
  if (m.to_player == 0 && m.reason != SaveReason::host_load) return false;
  const std::uint16_t count = save_part_count(m.total_size);
  if (count == 0 || m.count != count || m.index >= count) return false;
  return m.data.size() == save_part_size(m.total_size, m.index);
}

Error encode_body(const SavePart& m, Writer& w) {
  if (!valid_save_part(m)) return Error::bad_value;
  w.u8(m.player_number);
  w.u8(m.to_player);
  w.u32(m.transfer_id);
  w.u8(static_cast<std::uint8_t>(m.reason));
  w.u32(m.total_size);
  w.u32(m.crc32);
  w.u16(m.index);
  w.u16(m.count);
  w.bytes(m.data.data(), m.data.size());
  return Error::none;
}

bool valid_save_offer(const SaveOffer& m) {
  return valid_player_or_self(m.player_number) && m.offer_id != 0 && m.game_id != 0 && save_part_count(m.total_size) != 0;
}

Error encode_body(const SaveOffer& m, Writer& w) {
  if (!valid_save_offer(m)) return Error::bad_value;
  w.u8(m.player_number);
  w.u32(m.offer_id);
  w.u64(m.game_id);
  w.u32(m.age_s);
  w.u32(m.total_size);
  w.u32(m.crc32);
  w.u32(m.base_crc32);
  w.u8(m.led ? 1 : 0);
  w.u8(m.gold_own ? 1 : 0);
  return Error::none;
}

bool valid_save_offer_answer(const SaveOfferAnswer& m) {
  return valid_player(m.to_player) && m.offer_id != 0 && (m.answer == SaveAnswer::take || m.answer == SaveAnswer::keep);
}

Error encode_body(const SaveOfferAnswer& m, Writer& w) {
  if (!valid_save_offer_answer(m)) return Error::bad_value;
  w.u8(m.to_player);
  w.u32(m.offer_id);
  w.u8(static_cast<std::uint8_t>(m.answer));
  return Error::none;
}

Error encode_body(const FlagOrigin& m, Writer& w) {
  if (!valid_player(m.player_number)) return Error::bad_value;
  COOP_TRY(check_flags(m.flags, 1, Deltas::allowed));
  w.u8(m.player_number);
  write_flags(m.flags, w);
  return Error::none;
}

Error encode_body(const FlagSnapshot& m, Writer& w) {
  if (m.part_count == 0 || m.part >= m.part_count) return Error::bad_value;
  COOP_TRY(check_flags(m.flags, 0, Deltas::refused));
  w.u16(m.part);
  w.u16(m.part_count);
  write_flags(m.flags, w);
  return Error::none;
}

Error encode_body(const Host& m, Writer& w) {
  if (!valid_player(m.player_number)) return Error::bad_value;
  w.u8(m.player_number);
  return Error::none;
}

// The name fields of Equipment, in component order.
struct EquipName {
  EquipComponent id;
  std::optional<std::string> Equipment::*field;
};
constexpr EquipName kEquipNames[] = {
    {EquipComponent::weapon, &Equipment::weapon},   {EquipComponent::shield, &Equipment::shield},
    {EquipComponent::armor, &Equipment::armor},     {EquipComponent::boots, &Equipment::boots},
    {EquipComponent::head, &Equipment::head},       {EquipComponent::hand, &Equipment::hand},
    {EquipComponent::ocarina, &Equipment::ocarina}, {EquipComponent::arrow, &Equipment::arrow},
    {EquipComponent::held, &Equipment::held},
    {EquipComponent::weapon_slot, &Equipment::weapon_slot},
    {EquipComponent::sub_weapon, &Equipment::sub_weapon},
    {EquipComponent::third_weapon, &Equipment::third_weapon},
    {EquipComponent::tool, &Equipment::tool},
    {EquipComponent::sub_tool, &Equipment::sub_tool},
};

Error encode_body(const PlayerEquip& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  for (const EquipName& n : kEquipNames) {
    if (const auto& name = m.equipment.*n.field) COOP_TRY(check_string(*name, kMaxEquipNameChars));
  }
  if (m.equipment.color && *m.equipment.color > 0xFFFFFFu) return Error::bad_value;
  w.u8(m.player_number);
  for (const EquipName& n : kEquipNames) {
    const auto& name = m.equipment.*n.field;
    if (!name) continue;
    w.u16(static_cast<std::uint16_t>(n.id));
    const std::size_t at = w.begin_length();
    w.str(*name);
    w.finish_length(at);
  }
  if (m.equipment.drawn) {
    w.u16(static_cast<std::uint16_t>(EquipComponent::drawn));
    w.u16(1);
    w.u8(*m.equipment.drawn);
  }
  if (m.equipment.lit) {
    w.u16(static_cast<std::uint16_t>(EquipComponent::lit));
    w.u16(1);
    w.u8(*m.equipment.lit);
  }
  if (m.equipment.look) {
    w.u16(static_cast<std::uint16_t>(EquipComponent::look));
    w.u16(4);
    w.u32(*m.equipment.look);
  }
  if (m.equipment.item) {
    w.u16(static_cast<std::uint16_t>(EquipComponent::item));
    w.u16(4);
    w.u32(static_cast<std::uint32_t>(*m.equipment.item));
  }
  if (m.equipment.aura) {
    w.u16(static_cast<std::uint16_t>(EquipComponent::aura));
    w.u16(2);
    w.u16(*m.equipment.aura);
  }
  if (m.equipment.color) {
    const std::uint32_t rgb = *m.equipment.color;
    w.u16(static_cast<std::uint16_t>(EquipComponent::color));
    w.u16(3);
    w.u8(static_cast<std::uint8_t>(rgb >> 16));
    w.u8(static_cast<std::uint8_t>(rgb >> 8));
    w.u8(static_cast<std::uint8_t>(rgb));
  }
  return Error::none;
}

// ---------------------------------------------------------------- objects: encode

Error check_object_id(const ObjectId& id) {
  switch (id.kind) {
    case ObjectKind::placed: return id.maker == 0 ? Error::none : Error::bad_value;
    case ObjectKind::made: return valid_player(id.maker) ? Error::none : Error::bad_value;
  }
  return Error::bad_value;
}

void write_object_id(const ObjectId& id, Writer& w) {
  w.u8(static_cast<std::uint8_t>(id.kind));
  w.u8(id.maker);
  w.u64(id.value);
}

// Components 25-28 (KeyedValues): keys rising (owner, then name), each once; no remove in a full list; finite.
bool keyed_before(const KeyedValue& a, const KeyedValue& b) {
  return a.owner != b.owner ? a.owner < b.owner : a.name < b.name;
}

Error check_keyed_value(const KeyedValue& v, bool full) {
  if (std::holds_alternative<KeyedRemove>(v.value)) return full ? Error::bad_value : Error::none;
  if (const auto* f = std::get_if<float>(&v.value); f && !std::isfinite(*f)) return Error::bad_value;
  if (const auto* p = std::get_if<Vec3>(&v.value); p && !all_finite(*p)) return Error::bad_value;
  return Error::none;
}

Error check_keyed(const KeyedValues& k) {
  if (k.values.size() > kMaxKeyedValues) return Error::bad_value;
  for (std::size_t i = 0; i < k.values.size(); ++i) {
    if (i > 0 && !keyed_before(k.values[i - 1], k.values[i])) return Error::bad_value;
    COOP_TRY(check_keyed_value(k.values[i], k.full));
  }
  return Error::none;
}

void write_keyed(const KeyedValues& k, Writer& w) {
  w.u8(k.full ? 1 : 0);
  w.u16(static_cast<std::uint16_t>(k.values.size()));
  for (const KeyedValue& v : k.values) {
    w.u64(v.owner);
    w.u32(v.name);
    w.u8(static_cast<std::uint8_t>(v.value.index()));
    if (const auto* i = std::get_if<std::int32_t>(&v.value)) w.u32(static_cast<std::uint32_t>(*i));
    if (const auto* f = std::get_if<float>(&v.value)) w.f32(*f);
    if (const auto* p = std::get_if<Vec3>(&v.value)) {
      for (float f : *p) w.f32(f);
    }
    if (const auto* t = std::get_if<std::uint64_t>(&v.value)) w.u64(*t);
  }
}

// Component 23's body (BossOrders), also each part's in component 32.
Error check_orders(const BossOrders& b) {
  if (b.recent.size() > kMaxBossOrders) return Error::bad_value;
  std::uint32_t before = 0;
  for (const BossOrder& o : b.recent) {
    if (o.seq == 0 || o.seq <= before || o.seq > b.seq) return Error::bad_value;
    before = o.seq;
  }
  return Error::none;
}

void write_orders(const BossOrders& b, Writer& w) {
  w.u32(b.seq);
  w.u8(static_cast<std::uint8_t>(b.recent.size()));
  for (const BossOrder& o : b.recent) {
    w.u32(o.seq);
    w.u32(o.type);
    w.bytes(o.payload.data(), o.payload.size());
  }
}

Error read_orders(Reader& c, BossOrders& b) {
  std::uint8_t count = 0;
  COOP_READ(c.u32(b.seq));
  COOP_READ(c.u8(count));
  if (count > kMaxBossOrders) return Error::bad_value;
  std::uint32_t before = 0;
  for (std::uint8_t i = 0; i < count; ++i) {
    BossOrder& o = b.recent.emplace_back();
    COOP_READ(c.u32(o.seq));
    COOP_READ(c.u32(o.type));
    if (o.seq == 0 || o.seq <= before || o.seq > b.seq) return Error::bad_value;
    before = o.seq;
    for (std::uint8_t& byte : o.payload) COOP_READ(c.u8(byte));
  }
  return Error::none;
}

// Component 32 (design-boss-part-targets S4): at most kMaxBossPartOrders parts, each `to` once, each as component 23.
Error check_part_orders(const BossPartOrders& p) {
  if (p.parts.size() > kMaxBossPartOrders) return Error::bad_value;
  std::array<bool, 256> seen{};
  for (const BossPartOrder& part : p.parts) {
    if (std::exchange(seen[part.to], true)) return Error::bad_value;
    COOP_TRY(check_orders(part.orders));
  }
  return Error::none;
}

// Component 45 (fix-twinrova-beam): 1 to 4 valid slots, none twice.
Error check_look_ik(const BossLookIk& l) {
  if (l.slots.empty() || l.slots.size() > kMaxLookIkSlots) return Error::bad_value;
  for (std::size_t i = 0; i < l.slots.size(); ++i) {
    if (!ValidLookIkSlot(l.slots[i])) return Error::bad_value;
    for (std::size_t j = 0; j < i; ++j) {
      if (l.slots[j].controller == l.slots[i].controller && l.slots[j].index == l.slots[i].index) {
        return Error::bad_value;
      }
    }
  }
  return Error::none;
}

// Component 39 (design-ganon-copy-shots-0144): rising seqs, each body valid, all of them within the sample's room.
Error check_shooter_bodies(const BossShooterBodies& b) {
  if (b.recent.size() > kMaxBossShooterCalls) return Error::bad_value;
  std::uint32_t before = 0;
  std::size_t bytes = 1;
  for (const BossShooterBody& o : b.recent) {
    if (o.seq <= before || !ValidShooterBody(o)) return Error::bad_value;
    before = o.seq;
    bytes += ShooterBodyBytes(o);
  }
  return bytes <= kMaxShooterBodyBytes ? Error::none : Error::bad_value;
}

// Component 51 (fix-twinrova-field).
Error check_shot_fields(const ShotFields& f) {
  if (f.recent.size() > kMaxShotFields) return Error::bad_value;
  std::uint32_t before = 0;
  std::size_t bytes = 0;
  for (const ShotField& o : f.recent) {
    if (o.seq <= before || o.seq > f.seq || !ValidShotField(o)) return Error::bad_value;
    before = o.seq;
    bytes += ShooterBodyBytes(o.shoot);
  }
  if (f.live.size() > kMaxLiveShotFields) return Error::bad_value;
  std::uint32_t live_before = 0;
  for (const std::uint32_t seq : f.live) {
    if (seq <= live_before || seq > f.seq) return Error::bad_value;
    live_before = seq;
  }
  return bytes <= kMaxShooterBodyBytes ? Error::none : Error::bad_value;
}

Error check_object_state(const ObjectState& s) {
  if (s.position && !all_finite(*s.position)) return Error::bad_value;
  if (s.velocity && !all_finite(*s.velocity)) return Error::bad_value;
  if (s.rotation && !all_finite(*s.rotation)) return Error::bad_value;
  if (s.fuse && !std::isfinite(*s.fuse)) return Error::bad_value;
  if (s.animation) {
    COOP_TRY(check_string(s.animation->name, kMaxAnimationChars));
    if (!std::isfinite(s.animation->frame) || !std::isfinite(s.animation->rate)) {
      return Error::bad_value;
    }
  }
  if (s.slots) {
    if (s.slots->size() > kMaxObjectSlots) return Error::bad_value;
    std::uint32_t seen = 0;
    for (const SlotAnimation& a : *s.slots) {
      if (a.slot < 1 || a.slot > kMaxSlotIndex || (seen & (1u << a.slot))) return Error::bad_value;
      seen |= 1u << a.slot;
      COOP_TRY(check_string(a.animation.name, kMaxAnimationChars));
      if (!std::isfinite(a.animation.frame) || !std::isfinite(a.animation.rate)) {
        return Error::bad_value;
      }
    }
  }
  if (s.hit && s.hit->seq == 0) return Error::bad_value;  // (seqs count from 1)
  if (s.strike && s.strike->seq == 0) return Error::bad_value;
  if (s.variants) {
    if (s.variants->recent.size() > kMaxBossVariants) return Error::bad_value;
    std::uint32_t before = 0;
    for (const BossVariant& v : s.variants->recent) {
      if (v.seq == 0 || v.seq <= before || !ValidVariantName(v.name)) return Error::bad_value;
      for (const auto& p : v.places) {
        if (p && (v.name.empty() || !all_finite(*p))) return Error::bad_value;
      }
      before = v.seq;
    }
  }
  if (s.slot) COOP_TRY(check_object_id(s.slot->maker));  // design-child-ids-0142 P1
  if (s.shots) {
    if (s.shots->recent.size() > kMaxBossShots) return Error::bad_value;
    std::uint32_t before = 0;
    for (const BossShot& o : s.shots->recent) {
      if (o.seq == 0 || o.seq <= before || o.seq > s.shots->seq || !ValidShotName(o.name) || !all_finite(o.position)) {
        return Error::bad_value;
      }
      before = o.seq;
    }
  }
  for (const auto* k : {&s.brain, &s.plugs, &s.clocks, &s.events}) {
    if (*k) COOP_TRY(check_keyed(**k));
  }
  if (s.orders) COOP_TRY(check_orders(*s.orders));
  if (s.part_orders) COOP_TRY(check_part_orders(*s.part_orders));
  if (s.aim) {  // design-boss-target-steer-0142 P1
    if (s.aim->player > kMaxPlayers || s.aim->hits.size() > kMaxBossAimHits) return Error::bad_value;
    std::uint32_t before = 0;
    for (const BossAimHit& h : s.aim->hits) {
      if (h.seq <= before || h.player < 1 || h.player > kMaxPlayers || h.quarters < 0 ||
          h.quarters > kMaxBossAimQuarters || !all_finite(h.at)) {
        return Error::bad_value;
      }
      before = h.seq;
    }
  }
  if (s.ask && s.ask->seq == 0) return Error::bad_value;  // design-boss-event-flag-0142 P1
  if (s.status) COOP_TRY(check_status(*s.status));
  if (s.look) {
    const ObjectLook& l = *s.look;
    for (const float v : {l.stun, l.stun_shown, l.hurt[0], l.hurt[1], l.hurt[2], l.hurt[3], l.damage, l.damage_shown}) {
      if (!std::isfinite(v)) return Error::bad_value;
    }
  }
  if (s.shooter_body) COOP_TRY(check_shooter_bodies(*s.shooter_body));  // design-ganon-copy-shots-0144
  if (s.shot_fields) COOP_TRY(check_shot_fields(*s.shot_fields));      // fix-twinrova-field
  if (s.look_ik) COOP_TRY(check_look_ik(*s.look_ik));                  // fix-twinrova-beam
  if (s.shot_look && *s.shot_look > 0x0f) return Error::bad_value;    // design-trial-weapon-looks-0144 P5
  if (s.actor && *s.actor == 0) return Error::bad_value;              // fix-brain-root-null-c9a58-0152
  if (s.anim_plays && (s.anim_plays->empty() || s.anim_plays->size() > 1 + kMaxObjectSlots)) {
    return Error::bad_value;  // design-boss-copy-smooth-0151 S1
  }
  if (s.shooter) {
    if (s.shooter->recent.size() > kMaxBossShooterCalls) return Error::bad_value;
    std::uint32_t before = 0;
    for (const BossShooterCall& o : s.shooter->recent) {
      if (o.seq == 0 || o.seq <= before || o.seq > s.shooter->seq) return Error::bad_value;
      const auto k = static_cast<std::uint8_t>(o.kind);
      if (k < 1 || k > 4) return Error::bad_value;
      // Bytes past the kind's wire tail never go out: a list that holds any would not read back the same.
      for (std::size_t i = BossShooterTailOnWire(o.kind); i < o.tail.size(); ++i) {
        if (o.tail[i] != 0) return Error::bad_value;
      }
      before = o.seq;
    }
  }
  if (s.bsa) {
    const auto finite = [](const BossAction& a) {
      for (const auto& p : a.places) {
        if (p && !all_finite(*p)) return false;
      }
      return !a.extra || all_finite(*a.extra);
    };
    if (s.bsa->action && !finite(*s.bsa->action)) return Error::bad_value;
    if (s.bsa->recent.size() > kMaxBossChanges) return Error::bad_value;
    std::uint32_t before = 0;
    for (const BossChange& c : s.bsa->recent) {
      if (c.seq == 0 || c.seq <= before || c.seq > s.bsa->seq) return Error::bad_value;
      before = c.seq;
      if (const auto* a = std::get_if<BossAction>(&c.what); a != nullptr && !finite(*a)) {
        return Error::bad_value;
      }
    }
  }
  return Error::none;
}

// Component 20, a boss's brain and action verbs (BossBsa). An action's
// optional parts are named by one bit each in a mask byte (bits 0 to 2 the
// places, 3 the extra pair, 4 "the verb changed").
void write_boss_action(const BossAction& a, Writer& w) {
  w.u32(static_cast<std::uint32_t>(a.verb));
  w.u32(static_cast<std::uint32_t>(a.slot));
  w.u16(a.flags);
  std::uint8_t mask = 0;
  for (std::size_t i = 0; i < a.places.size(); ++i) {
    if (a.places[i]) mask |= static_cast<std::uint8_t>(1u << i);
  }
  if (a.extra) mask |= 1u << 3;
  if (a.changed) mask |= 1u << 4;
  w.u8(mask);
  for (const auto& p : a.places) {
    if (p) {
      for (float f : *p) w.f32(f);
    }
  }
  if (a.extra) {
    for (float f : *a.extra) w.f32(f);
  }
}

void write_bsa(const BossBsa& b, Writer& w) {
  w.u32(b.seq);
  w.u32(static_cast<std::uint32_t>(b.brain_verb));
  w.u8(b.action ? 1 : 0);
  if (b.action) write_boss_action(*b.action, w);
  w.u8(static_cast<std::uint8_t>(b.recent.size()));
  for (const BossChange& c : b.recent) {
    w.u32(c.seq);
    if (const auto* brain = std::get_if<BossBrain>(&c.what)) {
      w.u8(0);
      w.u32(static_cast<std::uint32_t>(brain->verb));
      w.u8(brain->force ? 1 : 0);
    } else {
      w.u8(1);
      write_boss_action(std::get<BossAction>(c.what), w);
    }
  }
}

// One body of components 39 and 51.
void write_shooter_body(Writer& w, const BossShooterBody& o) {
  w.u32(o.seq);
  w.u8(static_cast<std::uint8_t>(o.kind));
  w.u8(o.cls);
  w.str(o.name);
  w.bytes(o.plain.data(), o.plain.size());  // (its size: the class's)
  w.u8(static_cast<std::uint8_t>(o.list.size()));
  for (const ShooterValue& v : o.list) {
    w.u8(static_cast<std::uint8_t>(v.type));
    w.str(v.name);
    w.bytes(v.value.data(), ShooterValueBytes(v.type));
  }
}

void write_object_state(const ObjectState& s, Writer& w) {
  auto component = [&w](ObjectComponent id, auto&& write) {
    w.u16(static_cast<std::uint16_t>(id));
    const std::size_t at = w.begin_length();
    write();
    w.finish_length(at);
  };
  component(ObjectComponent::time, [&] {
    w.u64(s.time.server_time_us);
    w.u32(s.time.sequence);
  });
  if (s.position) component(ObjectComponent::position, [&] { for (float f : *s.position) w.f32(f); });
  if (s.velocity) component(ObjectComponent::velocity, [&] { for (float f : *s.velocity) w.f32(f); });
  if (s.rotation) component(ObjectComponent::rotation, [&] { for (float f : *s.rotation) w.f32(f); });
  if (s.animation) {
    component(ObjectComponent::animation, [&] {
      w.str(s.animation->name);
      w.f32(s.animation->frame);
      w.f32(s.animation->rate);
    });
  }
  if (s.life) {
    component(ObjectComponent::life, [&] {
      w.u32(static_cast<std::uint32_t>(s.life->life));
      w.u32(static_cast<std::uint32_t>(s.life->max));
    });
  }
  if (s.fuse) component(ObjectComponent::fuse, [&] { w.f32(*s.fuse); });
  if (s.state) component(ObjectComponent::state, [&] { w.u8(*s.state); });
  if (s.slots) {
    component(ObjectComponent::slots, [&] {
      w.u8(static_cast<std::uint8_t>(s.slots->size()));
      for (const SlotAnimation& a : *s.slots) {
        w.u8(a.slot);
        w.str(a.animation.name);
        w.f32(a.animation.frame);
        w.f32(a.animation.rate);
      }
    });
  }
  if (s.bsa) component(ObjectComponent::bsa, [&] { write_bsa(*s.bsa, w); });
  if (s.hit) {
    component(ObjectComponent::hit, [&] {
      w.u32(s.hit->seq);
      for (std::uint32_t word : s.hit->record) w.u32(word);
    });
  }
  if (s.strike) {
    component(ObjectComponent::strike, [&] {
      w.u32(s.strike->seq);
      for (std::uint32_t word : s.strike->kind) w.u32(word);
    });
  }
  if (s.orders) {
    component(ObjectComponent::orders, [&] { write_orders(*s.orders, w); });
  }
  if (s.aim) {
    component(ObjectComponent::aim, [&] {  // design-boss-target-steer-0142 P1
      w.u8(s.aim->player);
      w.u8(static_cast<std::uint8_t>(s.aim->hits.size()));
      for (const BossAimHit& h : s.aim->hits) {
        w.u32(h.seq);
        w.u8(h.player);
        w.u32(static_cast<std::uint32_t>(h.quarters));
        for (const float f : h.at) w.f32(f);
      }
    });
  }
  const auto has_kind = [](const BossAimHit& h) { return h.kind.has_value(); };
  if (s.aim && std::any_of(s.aim->hits.begin(), s.aim->hits.end(), has_kind)) {
    component(ObjectComponent::aim_kinds, [&] {  // fix-boss-target-t2-0151
      w.u8(static_cast<std::uint8_t>(std::count_if(s.aim->hits.begin(), s.aim->hits.end(), has_kind)));
      for (const BossAimHit& h : s.aim->hits) {
        if (!h.kind) continue;
        w.u32(h.seq);
        for (const std::uint32_t word : *h.kind) w.u32(word);
      }
    });
  }
  if (s.ask) {
    component(ObjectComponent::ask, [&] { w.u32(s.ask->seq); });  // design-boss-event-flag-0142 P1
  }
  if (s.part_orders) {
    component(ObjectComponent::part_orders, [&] {  // design-boss-part-targets S4
      w.u8(static_cast<std::uint8_t>(s.part_orders->parts.size()));
      for (const BossPartOrder& p : s.part_orders->parts) {
        w.u8(p.to);
        write_orders(p.orders, w);
      }
    });
  }
  if (s.rally_done) {
    component(ObjectComponent::rally_done, [&] { w.u16(*s.rally_done); });  // the final rally volley (2 bytes)
  }
  if (s.guard) {
    component(ObjectComponent::guard, [&] { w.u8(*s.guard); });  // design-boss-owner-model-0144 P2 (1 byte)
  }
  if (s.slot) {
    component(ObjectComponent::slot, [&] {  // design-child-ids-0142 P1: maker id, holder hash, item (15 bytes)
      write_object_id(s.slot->maker, w);
      w.u32(s.slot->holder);
      w.u8(s.slot->item);
    });
  }
  if (s.shots) {
    component(ObjectComponent::shots, [&] {
      w.u32(s.shots->seq);
      w.u8(static_cast<std::uint8_t>(s.shots->recent.size()));
      for (const BossShot& o : s.shots->recent) {
        w.u32(o.seq);
        w.str(o.name);
        for (float f : o.position) w.f32(f);
      }
    });
  }
  if (s.variants) {
    component(ObjectComponent::variants, [&] {
      w.u8(static_cast<std::uint8_t>(s.variants->recent.size()));
      for (const BossVariant& v : s.variants->recent) {
        w.u32(v.seq);
        w.str(v.name);
        std::uint8_t mask = 0;  // (row 222: a named ask's places, BossVariant::places)
        for (std::size_t i = 0; i < v.places.size(); ++i) {
          if (v.places[i]) mask |= static_cast<std::uint8_t>(1u << i);
        }
        w.u8(mask);
        for (const auto& p : v.places) {
          if (p) {
            for (float f : *p) w.f32(f);
          }
        }
        w.u32(v.kind);  // (row 222: the ask's place kind)
      }
    });
  }
  if (s.brain) component(ObjectComponent::brain, [&] { write_keyed(*s.brain, w); });
  if (s.plugs) component(ObjectComponent::plugs, [&] { write_keyed(*s.plugs, w); });
  if (s.clocks) component(ObjectComponent::clocks, [&] { write_keyed(*s.clocks, w); });
  if (s.events) component(ObjectComponent::events, [&] { write_keyed(*s.events, w); });
  if (s.shooter) {
    component(ObjectComponent::shooter, [&] {
      w.u32(s.shooter->seq);
      w.u8(static_cast<std::uint8_t>(s.shooter->recent.size()));
      for (const BossShooterCall& o : s.shooter->recent) {
        w.u32(o.seq);
        w.u8(static_cast<std::uint8_t>(o.kind));
        w.u32(o.key);
        w.u32(static_cast<std::uint32_t>(o.asked));
        w.u32(static_cast<std::uint32_t>(o.index));
        w.bytes(o.tail.data(), BossShooterTailOnWire(o.kind));
      }
    });
  }
  if (s.shot_look) component(ObjectComponent::shot_look, [&] { w.u8(*s.shot_look); });  // weapon looks P5
  if (s.look_ik) {
    component(ObjectComponent::look_ik, [&] {  // fix-twinrova-beam
      w.u8(static_cast<std::uint8_t>(s.look_ik->slots.size()));
      for (const LookIkSlot& l : s.look_ik->slots) {
        w.u32(l.controller);
        w.u32(l.variation);
        w.u32(l.word);
        for (const float v : l.at) w.f32(v);
        for (const float v : l.offset) w.f32(v);
        w.u8(l.index);
        w.u8(l.active ? 1 : 0);
        w.u8(l.mode);
      }
    });
  }
  if (s.actor) component(ObjectComponent::actor, [&] { w.u32(*s.actor); });             // fix-brain-root-null-c9a58-0152
  if (s.anim_plays) {  // design-boss-copy-smooth-0151 S1
    component(ObjectComponent::anim_plays, [&] {
      w.u8(static_cast<std::uint8_t>(s.anim_plays->size()));
      for (const std::uint8_t n : *s.anim_plays) w.u8(n);
    });
  }
  if (s.shooter_body) {
    component(ObjectComponent::shooter_body, [&] {  // design-ganon-copy-shots-0144
      w.u8(static_cast<std::uint8_t>(s.shooter_body->recent.size()));
      for (const BossShooterBody& o : s.shooter_body->recent) {
        write_shooter_body(w, o);
      }
    });
  }
  if (s.shot_fields) {
    component(ObjectComponent::shot_fields, [&] {  // fix-twinrova-field
      w.u32(s.shot_fields->seq);
      w.u8(static_cast<std::uint8_t>(s.shot_fields->recent.size()));
      for (const ShotField& f : s.shot_fields->recent) {
        w.u32(f.shot_key);
        w.u32(static_cast<std::uint32_t>(f.shot_index));
        w.bytes(f.tail.data(), f.tail.size());
        write_shooter_body(w, f.shoot);  // (its seq is the field's)
      }
      w.u8(static_cast<std::uint8_t>(s.shot_fields->live.size()));
      for (const std::uint32_t seq : s.shot_fields->live) w.u32(seq);
    });
  }
  if (s.status) component(ObjectComponent::status, [&] { write_status(w, *s.status); });  // design-enemy-status-looks P1
  if (s.look) {
    component(ObjectComponent::look, [&] {  // row 344: the stun pair; row 349: the hurt and damage looks when not 0
      const ObjectLook& l = *s.look;
      const bool hurt = l.hurt != std::array<float, 4>{};
      const bool damage = l.damage != 0.0f || l.damage_shown != 0.0f;
      w.u8(static_cast<std::uint8_t>(object_look::stun | object_look::stun_shown | (hurt ? object_look::hurt : 0) |
                                     (damage ? object_look::damage | object_look::damage_shown : 0)));
      w.f32(l.stun);
      w.f32(l.stun_shown);
      if (hurt) {
        for (const float v : l.hurt) w.f32(v);
      }
      if (damage) {
        w.f32(l.damage);
        w.f32(l.damage_shown);
      }
    });
  }
}

}  // namespace

bool ValidShotName(std::string_view name) {
  return !name.empty() && name.size() <= kMaxBossShotChars &&
         std::all_of(name.begin(), name.end(), [](char ch) { return ch >= 0x21 && ch <= 0x7e; });
}

bool ValidLookIkSlot(const LookIkSlot& s) {
  const auto finite = [](float v) { return std::isfinite(v); };
  return s.controller != 0 && s.index < 8 && std::all_of(s.at.begin(), s.at.end(), finite) &&
         std::all_of(s.offset.begin(), s.offset.end(), finite);
}

bool ValidShooterBody(const BossShooterBody& b) {
  const auto printable = [](std::string_view s) {
    return std::all_of(s.begin(), s.end(), [](char ch) { return ch >= 0x20 && ch <= 0x7e; });
  };
  const std::optional<std::size_t> plain = ShooterPlainBytes(b.kind, b.cls);
  if (b.seq == 0 || !plain || b.plain.size() != *plain || b.name.size() > kMaxShooterBodyName || !printable(b.name) ||
      (b.kind != BossShooterKind::prepare && !b.name.empty()) || b.list.size() > kMaxShooterBodyValues) {
    return false;
  }
  for (const ShooterValue& v : b.list) {
    const auto type = static_cast<std::uint8_t>(v.type);
    if (type < 2 || type > 5 || v.name.empty() || v.name.size() > kMaxShooterBodyValueName || !printable(v.name)) {
      return false;
    }
    for (std::size_t i = ShooterValueBytes(v.type); i < v.value.size(); ++i) {
      if (v.value[i] != 0) return false;
    }
    if (v.type == ShooterValueType::boolean && v.value[0] > 1) return false;
    if (v.type == ShooterValueType::f32 || v.type == ShooterValueType::vec3) {
      for (std::size_t i = 0; i < ShooterValueBytes(v.type); i += 4) {
        float x = 0;
        std::memcpy(&x, v.value.data() + i, 4);
        if (!std::isfinite(x)) return false;
      }
    }
  }
  return true;
}

bool ValidShotField(const ShotField& f) {
  if (f.shot_key == 0 || f.shot_index < 0 || f.seq != f.shoot.seq || f.shoot.kind != BossShooterKind::shoot ||
      f.shoot.cls != 2 || !ValidShooterBody(f.shoot)) {
    return false;
  }
  std::array<float, 3> at{};
  std::memcpy(at.data(), f.shoot.plain.data() + kShotFieldPlace, sizeof at);
  return std::all_of(at.begin(), at.end(), [](float v) { return std::isfinite(v); });
}

std::size_t ShooterBodyBytes(const BossShooterBody& b) {
  std::size_t n = 4 + 1 + 1 + 2 + b.name.size() + b.plain.size() + 1;
  for (const ShooterValue& v : b.list) n += 1 + 2 + v.name.size() + ShooterValueBytes(v.type);
  return n;
}

bool ValidVariantName(std::string_view name) {
  if (name.size() > kMaxBossVariantChars) return false;
  for (const char ch : name) {
    if (ch < 0x21 || ch > 0x7e) return false;  // printable ASCII, no space
  }
  return true;
}

KeyedValues MergeKeyed(const KeyedValues* kept, const KeyedValues& in, std::size_t& dropped) {
  KeyedValues out;
  out.full = true;
  if (!in.full && kept) out.values = kept->values;
  for (const KeyedValue& v : in.values) {
    const auto at = std::lower_bound(out.values.begin(), out.values.end(), v, keyed_before);
    const bool there = at != out.values.end() && at->owner == v.owner && at->name == v.name;
    if (std::holds_alternative<KeyedRemove>(v.value)) {
      if (there) out.values.erase(at);
    } else if (there) {
      at->value = v.value;
    } else if (out.values.size() >= kMaxKeyedValues) {
      ++dropped;
    } else {
      out.values.insert(at, v);
    }
  }
  return out;
}

std::size_t KeepKeyed(const ObjectState* kept, ObjectState& s) {
  std::size_t dropped = 0;
  auto keep = [&](std::optional<KeyedValues> ObjectState::*list) {
    const std::optional<KeyedValues>* old = kept ? &(kept->*list) : nullptr;
    if (!(s.*list)) {
      if (old && *old) s.*list = **old;
      return;
    }
    s.*list = MergeKeyed(old && *old ? &**old : nullptr, *(s.*list), dropped);
  };
  keep(&ObjectState::brain);
  keep(&ObjectState::plugs);
  keep(&ObjectState::clocks);
  keep(&ObjectState::events);
  return dropped;
}

namespace {

bool has_duplicate_id(const std::vector<ObjectPresence>& objects) {
  std::vector<ObjectId> ids;
  ids.reserve(objects.size());
  for (const ObjectPresence& o : objects) ids.push_back(o.id);
  std::sort(ids.begin(), ids.end());
  return std::adjacent_find(ids.begin(), ids.end()) != ids.end();
}

Error encode_body(const ObjectPresent& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_string(m.scene, kMaxSceneChars));
  if (m.objects.size() > kMaxPresentObjects) return Error::bad_value;
  for (const ObjectPresence& o : m.objects) COOP_TRY(check_object_id(o.id));
  if (has_duplicate_id(m.objects)) return Error::bad_value;
  w.u8(m.player_number);
  w.str(m.scene);
  w.u16(static_cast<std::uint16_t>(m.objects.size()));
  for (const ObjectPresence& o : m.objects) {
    write_object_id(o.id, w);
    w.u8(o.flags);
  }
  return Error::none;
}

Error encode_body(const ObjectOwner& m, Writer& w) {
  COOP_TRY(check_object_id(m.id));
  if (!valid_player_or_self(m.owner)) return Error::bad_value;
  write_object_id(m.id, w);
  w.u8(m.owner);
  w.u16(m.epoch);
  w.u32(m.group);
  return Error::none;
}

Error encode_body(const HandoverAsk& m, Writer& w) {
  COOP_TRY(check_object_id(m.id));
  if (!valid_player(m.to_player)) return Error::bad_value;
  write_object_id(m.id, w);
  w.u16(m.epoch);
  w.u8(m.to_player);
  return Error::none;
}

Error encode_body(const HandoverState& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_object_id(m.id));
  COOP_TRY(check_object_state(m.state));
  w.u8(m.player_number);
  write_object_id(m.id, w);
  w.u16(m.epoch);
  write_object_state(m.state, w);
  return Error::none;
}

Error check_group(const ObjectGroup& m) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  if (m.entries.empty() || m.entries.size() > kMaxGroupEntries) return Error::bad_value;
  std::vector<ObjectId> members;
  members.reserve(m.entries.size());
  for (const ObjectGroupEntry& e : m.entries) {
    COOP_TRY(check_object_id(e.member));
    COOP_TRY(check_object_id(e.root));
    if (e.flags & ~(object_group::boss | object_group::own_owner)) return Error::bad_value;
    members.push_back(e.member);
  }
  std::sort(members.begin(), members.end());
  if (std::adjacent_find(members.begin(), members.end()) != members.end()) {
    return Error::bad_value;
  }
  return Error::none;
}

Error encode_body(const ObjectGroup& m, Writer& w) {
  COOP_TRY(check_group(m));
  w.u8(m.player_number);
  w.u16(static_cast<std::uint16_t>(m.entries.size()));
  for (const ObjectGroupEntry& e : m.entries) {
    write_object_id(e.member, w);
    write_object_id(e.root, w);
    w.u8(e.flags);
  }
  return Error::none;
}

Error check_fish_lure(const FishLure& m) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  if (m.fish.size() > kMaxFishLures) return Error::bad_value;
  std::vector<ObjectId> ids;
  ids.reserve(m.fish.size());
  for (const FishLureEntry& e : m.fish) {
    COOP_TRY(check_object_id(e.id));
    if (e.flags & ~(fish_lure::hooked | fish_lure::drawn)) return Error::bad_value;
    // A fish with no lure in reach cannot be on it or swim at it.
    if (e.distance_cm == kFishLureNone && e.flags != 0) return Error::bad_value;
    ids.push_back(e.id);
  }
  std::sort(ids.begin(), ids.end());
  if (std::adjacent_find(ids.begin(), ids.end()) != ids.end()) return Error::bad_value;
  return Error::none;
}

Error encode_body(const FishLure& m, Writer& w) {
  COOP_TRY(check_fish_lure(m));
  w.u8(m.player_number);
  w.u16(static_cast<std::uint16_t>(m.fish.size()));
  for (const FishLureEntry& e : m.fish) {
    write_object_id(e.id, w);
    w.u16(e.distance_cm);
    w.u8(e.flags);
  }
  return Error::none;
}

Error encode_body(const ObjectSpawn& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_object_id(m.id));  // made, or placed (an owner naming its actor)
  COOP_TRY(check_string(m.actor, kMaxActorNameChars));
  if (m.actor.empty()) return Error::bad_value;
  COOP_TRY(check_object_state(m.state));
  w.u8(m.player_number);
  write_object_id(m.id, w);
  w.str(m.actor);
  w.u8(m.flags);
  write_object_state(m.state, w);
  return Error::none;
}

Error encode_body(const ObjectSample& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_object_id(m.id));
  COOP_TRY(check_object_state(m.state));
  w.u8(m.player_number);
  write_object_id(m.id, w);
  w.u16(m.epoch);
  write_object_state(m.state, w);
  return Error::none;
}

Error encode_body(const ObjectRemove& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_object_id(m.id));
  if (static_cast<std::uint8_t>(m.reason) > static_cast<std::uint8_t>(RemoveReason::picked_up)) {
    return Error::bad_value;
  }
  if (!all_finite(m.position) || !valid_player_or_self(m.breaker)) return Error::bad_value;
  if (m.own_hit ? (m.breaker == 0 || m.reason != RemoveReason::dead)
                : (m.breaker != 0 && m.reason == RemoveReason::hit)) {
    return Error::bad_value;  // (reason hit with a breaker is how own_hit is written)
  }
  w.u8(m.player_number);
  write_object_id(m.id, w);
  w.u16(m.epoch);
  w.u8(static_cast<std::uint8_t>(m.own_hit ? RemoveReason::hit : m.reason));
  for (float f : m.position) w.f32(f);
  if (m.breaker != 0) w.u8(m.breaker);
  return Error::none;
}

Error encode_body(const Damage& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_object_id(m.id));
  if (m.amount < 0 || !all_finite(m.position)) return Error::bad_value;
  if (m.hit_at && !all_finite(*m.hit_at)) return Error::bad_value;
  // Protocol 28: the rally tail only with cause rally_return, and that cause always with it.
  if (m.rally.has_value() != (m.cause == static_cast<std::uint8_t>(DamageCause::rally_return))) return Error::bad_value;
  if (m.rally && (!std::isfinite(m.rally->link_distance) || m.rally->link_distance < 0.0f)) return Error::bad_value;
  w.u8(m.player_number);
  write_object_id(m.id, w);
  w.u16(m.epoch);
  w.u32(static_cast<std::uint32_t>(m.amount));
  w.u8(m.cause);
  for (float f : m.position) w.f32(f);
  if (m.hit_at) {
    for (float f : *m.hit_at) w.f32(f);
  }
  if (m.hit_record) {
    for (std::uint32_t word : *m.hit_record) w.u32(word);
  }
  if (m.rally) {
    w.u32(m.rally->key);
    w.u32(static_cast<std::uint32_t>(m.rally->index));
    w.u32(m.rally->seq);
    w.f32(m.rally->link_distance);
  }
  return Error::none;
}


// Bones in increasing order; per bone u16 bone, u8 parts, u8 flags, then the
// parts it has: rotation u32 (smallest three; a 10-bit part of 1023 is refused),
// translation 3 x s16, scale 3 x s16.
Error check_pose_bones(const std::vector<PoseBone>& bones, std::size_t below) {
  if (bones.size() > kMaxPoseBones) return Error::bad_value;
  for (std::size_t i = 0; i < bones.size(); ++i) {
    const PoseBone& b = bones[i];
    if (b.bone >= below) return Error::bad_value;
    if (i > 0 && b.bone <= bones[i - 1].bone) return Error::bad_value;
    if (b.rotation && !valid_pose_rotation(*b.rotation)) return Error::bad_value;
  }
  return Error::none;
}

void write_pose_bones(const std::vector<PoseBone>& bones, Writer& w) {
  w.u16(static_cast<std::uint16_t>(bones.size()));
  for (const PoseBone& b : bones) {
    const std::uint8_t parts =
        (b.rotation ? pose_part::rotation : 0) | (b.translation ? pose_part::translation : 0) |
        (b.scale ? pose_part::scale : 0);
    w.u16(b.bone);
    w.u8(parts);
    w.u8(b.flags);
    if (b.rotation) w.u32(*b.rotation);
    if (b.translation) for (std::int16_t v : *b.translation) w.u16(static_cast<std::uint16_t>(v));
    if (b.scale) for (std::int16_t v : *b.scale) w.u16(static_cast<std::uint16_t>(v));
  }
}

Error encode_body(const PlayerPose& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_pose_bones(m.bones, kMaxPoseBones));
  w.u8(m.player_number);
  w.u64(m.time.server_time_us);
  w.u32(m.time.sequence);
  w.u32(m.skeleton);
  write_pose_bones(m.bones, w);
  return Error::none;
}

Error encode_body(const ObjectPose& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_object_id(m.id));
  if (m.total == 0 || m.total > kMaxPoseBones) return Error::bad_value;
  COOP_TRY(check_pose_bones(m.bones, m.total));
  w.u8(m.player_number);
  write_object_id(m.id, w);
  w.u16(m.epoch);
  w.u64(m.time.server_time_us);
  w.u32(m.time.sequence);
  w.u32(m.skeleton);
  w.u16(m.total);
  write_pose_bones(m.bones, w);
  return Error::none;
}
// ---------------------------------------------------------------- bodies: decode

template <std::size_t N>
Error read_array(Reader& r, std::array<std::uint8_t, N>& out) {
  std::span<const std::uint8_t> part;
  if (!r.take(N, part)) return Error::truncated;
  std::copy(part.begin(), part.end(), out.begin());
  return Error::none;
}

Error decode_body(Reader& r, Hello& m) {
  COOP_READ(r.u16(m.protocol_version));
  COOP_TRY(r.str(m.build_id, kMaxBuildIdChars));
  COOP_TRY(r.str(m.game_build_id, kMaxGameBuildIdChars));
  COOP_TRY(r.str(m.game_version, kMaxGameVersionChars));
  COOP_TRY(r.str(m.nickname, kMaxNicknameChars));
  if (m.nickname.empty()) return Error::bad_value;
  COOP_TRY(read_seeds(r, m.seeds, /*hashed=*/true));
  COOP_TRY(read_enemies(r, m.enemies));
  // Nothing more, the key share, the previous number (protocol 10), or both
  // in that order; anything else is trailing bytes.
  if (r.left() == kKeyShareBytes || r.left() == kKeyShareBytes + 1) {
    COOP_TRY(read_array(r, m.key_share.emplace()));
  }
  if (r.left() == 1) {
    std::uint8_t n = 0;
    COOP_READ(r.u8(n));
    if (!valid_player(n)) return Error::bad_value;
    m.previous_number = n;
  }
  return Error::none;
}

Error decode_body(Reader& r, Welcome& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player(m.player_number)) return Error::bad_value;
  COOP_READ(r.u64(m.server_time_us));
  COOP_READ(r.u16(m.tick_rate));
  if (m.tick_rate == 0) return Error::bad_value;
  std::uint8_t count = 0;
  COOP_READ(r.u8(count));
  if (count > kMaxPlayers) return Error::bad_value;
  m.players.clear();
  m.players.resize(count);
  // The new player and those already in each have their own number.
  std::uint32_t taken = 1u << m.player_number;
  for (auto& p : m.players) {
    COOP_READ(r.u8(p.number));
    if (!valid_player(p.number) || (taken & (1u << p.number))) return Error::bad_value;
    taken |= 1u << p.number;
    COOP_TRY(r.str(p.nickname, kMaxNicknameChars));
    if (p.nickname.empty()) return Error::bad_value;
  }
  return Error::none;
}

Error decode_body(Reader& r, Refused& m) {
  m = Refused{};
  std::uint8_t v = 0;
  COOP_READ(r.u8(v));
  m.reason = static_cast<RefuseReason>(v);
  if (m.reason != RefuseReason::wrong_world) return Error::none;  // (any bytes after: trailing, as before)
  JoinWorld& w = m.world.emplace();
  std::uint8_t mismatch = 0;
  COOP_READ(r.u8(mismatch));
  w.mismatch = static_cast<WorldMismatch>(mismatch);
  COOP_TRY(r.str(w.host_name, kMaxNicknameChars));
  COOP_TRY(r.str(w.host_release, kMaxBuildIdChars));
  COOP_TRY(read_seeds(r, w.host_seeds, /*hashed=*/false));
  std::uint8_t count = 0;
  COOP_READ(r.u8(count));
  if (count > kMaxModSettingEntries) return Error::bad_value;
  w.rando.assign(count, ModSetting{});
  for (ModSetting& s : w.rando) {
    COOP_TRY(r.str(s.mod_id, kMaxModIdChars));
    COOP_TRY(r.str(s.key, kMaxModSettingKeyChars));
    COOP_TRY(r.str(s.value, kMaxModSettingValueChars));
  }
  COOP_TRY(read_enemies(r, w.host_enemies));
  return check_join_world(w);
}


Error decode_body(Reader& r, JoinChallenge& m) {
  COOP_TRY(read_array(r, m.nonce));
  if (r.left() == kKeyShareBytes) COOP_TRY(read_array(r, m.key_share.emplace()));
  return Error::none;
}

Error decode_body(Reader& r, JoinProof& m) {
  COOP_TRY(read_array(r, m.proof));
  // Protocol 11: the sealed player key after it, or nothing.
  if (r.left() == kSealedPlayerKeyBytes) COOP_TRY(read_array(r, m.player_key.emplace()));
  return Error::none;
}

Error decode_body(Reader& r, RejoinToken& m) { return read_array(r, m.token); }

Error decode_body(Reader& r, RejoinClaim& m) { return read_array(r, m.token); }

Error decode_body(Reader& r, PlayerJoined& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player(m.player_number)) return Error::bad_value;
  COOP_TRY(r.str(m.nickname, kMaxNicknameChars));
  if (m.nickname.empty()) return Error::bad_value;
  return Error::none;
}

Error decode_body(Reader& r, PlayerName& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(r.str(m.nickname, kMaxNicknameChars));
  if (m.nickname.empty()) return Error::bad_value;
  return Error::none;
}

Error decode_body(Reader& r, PlayerLeft& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player(m.player_number)) return Error::bad_value;
  std::uint8_t v = 0;
  COOP_READ(r.u8(v));
  m.reason = static_cast<LeaveReason>(v);
  return Error::none;
}

Error decode_body(Reader& r, Ping& m) {
  COOP_READ(r.u64(m.sender_time_us));
  return Error::none;
}

Error decode_body(Reader& r, Pong& m) {
  COOP_READ(r.u64(m.ping_sender_time_us));
  COOP_READ(r.u64(m.receiver_time_us));
  return Error::none;
}

Error decode_body(Reader& r, PlayerStatus& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_READ(r.u8(m.flags));
  return Error::none;
}

Error decode_body(Reader& r, PlayerLife& m) {
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u16(m.life));
  COOP_READ(r.u16(m.max_life));
  return check_player_life(m);
}

Error decode_body(Reader& r, PlayerRide& m) {
  m = PlayerRide{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.flags));
  // The flags say what follows (a place with kRideFree), so a bad flags byte is refused as a bad value
  // here, before it can make the reader run past the end looking for a place that was never sent.
  if ((m.flags & ~(kRideRiding | kRideFree)) != 0 ||
      (m.flags & (kRideRiding | kRideFree)) == (kRideRiding | kRideFree)) {
    return Error::bad_value;
  }
  COOP_TRY(r.str(m.horse, kMaxRideHorseChars));
  for (float& f : m.offset) COOP_READ(r.f32(f));
  for (float& f : m.rotation) COOP_READ(r.f32(f));
  std::uint8_t has_animation = 0;
  COOP_READ(r.u8(has_animation));
  if (has_animation > 1) return Error::bad_value;
  if (has_animation == 1) {
    Animation a;
    COOP_TRY(r.str(a.name, kMaxAnimationChars));
    COOP_READ(r.f32(a.frame));
    COOP_READ(r.f32(a.rate));
    m.animation = std::move(a);
  }
  if ((m.flags & kRideFree) != 0) {
    for (float& f : m.place) COOP_READ(r.f32(f));
  }
  return check_player_ride(m);
}

Error check_navi_sample(const NaviSample& m) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  if ((m.flags & ~kNaviShown) != 0) return Error::bad_value;
  if (!all_finite(m.offset) || !all_finite(m.rotation)) return Error::bad_value;
  const bool shown = (m.flags & kNaviShown) != 0;
  for (float f : m.offset) {
    if (std::fabs(f) > kMaxNaviOffset || (!shown && f != 0.0f)) return Error::bad_value;
  }
  if (!shown && m.rotation != Quat{0.0f, 0.0f, 0.0f, 1.0f}) return Error::bad_value;
  return Error::none;
}

// NAVI_SAMPLE: u8 player, u8 flags, offset 3 x f32, rotation 4 x f32.
Error encode_body(const NaviSample& m, Writer& w) {
  COOP_TRY(check_navi_sample(m));
  w.u8(m.player_number);
  w.u8(m.flags);
  for (float f : m.offset) w.f32(f);
  for (float f : m.rotation) w.f32(f);
  return Error::none;
}

Error decode_body(Reader& r, NaviSample& m) {
  m = NaviSample{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.flags));
  for (float& f : m.offset) COOP_READ(r.f32(f));
  for (float& f : m.rotation) COOP_READ(r.f32(f));
  return check_navi_sample(m);
}

Error check_navi_state(const NaviState& m) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  if (m.type > kNaviAttentionAsEnemyGimmick) return Error::bad_value;
  if ((m.flags & ~(kNaviLockingOn | kNaviHidden)) != 0) return Error::bad_value;
  if (m.target > kMaxPlayers) return Error::bad_value;
  if (m.target != 0 && m.target == m.player_number) return Error::bad_value;
  if (!all_finite(m.rel)) return Error::bad_value;
  for (float f : m.rel) {
    if (std::fabs(f) > kMaxNaviOffset || (m.target == 0 && f != 0.0f)) return Error::bad_value;
  }
  return Error::none;
}

// NAVI_STATE: u8 player, u8 type, u8 flags, u8 target, rel 3 x f32.
Error encode_body(const NaviState& m, Writer& w) {
  COOP_TRY(check_navi_state(m));
  w.u8(m.player_number);
  w.u8(m.type);
  w.u8(m.flags);
  w.u8(m.target);
  for (float f : m.rel) w.f32(f);
  return Error::none;
}

Error decode_body(Reader& r, NaviState& m) {
  m = NaviState{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.type));
  COOP_READ(r.u8(m.flags));
  COOP_READ(r.u8(m.target));
  for (float& f : m.rel) COOP_READ(r.f32(f));
  return check_navi_state(m);
}

// MIRROR_BODY (design-boss-darklink-morpha-0144 B2): u8 player, u32 epoch (not 0), u8 flags (bit 0 on; others refused),
// scene (string), place 3 x f32, yaw f32, animation (string), frame f32. On: scene 1 to 64 characters, animation 1 to
// kMaxMirrorAnimationChars, place each within kMaxMirrorPlace, yaw within kMaxMirrorYaw, frame 0 to kMaxMirrorFrame.
// Off: scene empty or 1 to 64, animation empty, place, yaw and frame zero.
Error check_mirror_body(const MirrorBody& m) {
  if (!valid_player_or_self(m.player_number) || m.epoch == 0) return Error::bad_value;
  if ((m.flags & ~kMirrorOn) != 0) return Error::bad_value;
  if (!all_finite(m.place) || !std::isfinite(m.yaw) || !std::isfinite(m.frame)) return Error::bad_value;
  const bool on = (m.flags & kMirrorOn) != 0;
  if (on) {
    if (m.scene.empty() || m.animation.empty()) return Error::bad_value;
    for (float f : m.place) {
      if (std::fabs(f) > kMaxMirrorPlace) return Error::bad_value;
    }
    if (std::fabs(m.yaw) > kMaxMirrorYaw || m.frame < 0.0f || m.frame > kMaxMirrorFrame) return Error::bad_value;
  } else if (!m.animation.empty() || m.place != Vec3{} || m.yaw != 0.0f || m.frame != 0.0f) {
    return Error::bad_value;
  }
  COOP_TRY(check_string(m.animation, kMaxMirrorAnimationChars));
  return check_string(m.scene, kMaxSceneChars);
}

Error encode_body(const MirrorBody& m, Writer& w) {
  COOP_TRY(check_mirror_body(m));
  w.u8(m.player_number);
  w.u32(m.epoch);
  w.u8(m.flags);
  w.str(m.scene);
  for (float f : m.place) w.f32(f);
  w.f32(m.yaw);
  w.str(m.animation);
  w.f32(m.frame);
  return Error::none;
}

Error decode_body(Reader& r, MirrorBody& m) {
  m = MirrorBody{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u32(m.epoch));
  COOP_READ(r.u8(m.flags));
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  for (float& f : m.place) COOP_READ(r.f32(f));
  COOP_READ(r.f32(m.yaw));
  COOP_TRY(r.str(m.animation, kMaxMirrorAnimationChars));
  COOP_READ(r.f32(m.frame));
  return check_mirror_body(m);
}

Error check_player_input(const PlayerInput& m) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  for (float f : m.view) {
    if (!std::isfinite(f) || std::fabs(f) > 1.5f) return Error::bad_value;  // unit vectors on the ground
  }
  const auto& b = m.frames;
  if (b.empty() || b[0] == 0 || b[0] > kMaxPlayerInputRuns ||
      b.size() != 1 + std::size_t{b[0]} * (1 + kPlayerInputFrameBytes)) {
    return Error::bad_value;
  }
  for (std::size_t n = 0; n < b[0]; ++n) {
    if (b[1 + n * (1 + kPlayerInputFrameBytes)] == 0) return Error::bad_value;  // a run of 0 frames
  }
  return Error::none;
}

// PLAYER_INPUT: u8 player, u32 sequence, view 4 x f32, the batch to the end.
Error encode_body(const PlayerInput& m, Writer& w) {
  COOP_TRY(check_player_input(m));
  w.u8(m.player_number);
  w.u32(m.sequence);
  for (float f : m.view) w.f32(f);
  w.bytes(m.frames.data(), m.frames.size());
  return Error::none;
}

Error decode_body(Reader& r, PlayerInput& m) {
  m = PlayerInput{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u32(m.sequence));
  for (float& f : m.view) COOP_READ(r.f32(f));
  std::span<const std::uint8_t> rest;
  r.take(r.left(), rest);
  m.frames.assign(rest.begin(), rest.end());
  return check_player_input(m);
}

Error decode_body(Reader& r, Chat& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(r.str(m.text, kMaxChatChars));
  return Error::none;
}

// WHISPER: u8 player field, u8 target (1 to kMaxPlayers, not the sender), text (1 to kMaxChatChars characters).
Error check_whisper(const Whisper& m) {
  if (!valid_player_or_self(m.player_number) || !valid_player(m.target)) return Error::bad_value;
  if (m.player_number == m.target) return Error::bad_value;
  if (m.text.empty()) return Error::bad_value;
  return Error::none;
}

Error decode_body(Reader& r, Whisper& m) {
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.target));
  COOP_TRY(r.str(m.text, kMaxChatChars));
  return check_whisper(m);
}

template <std::size_t N>
Error read_floats(Reader& c, std::array<float, N>& v) {
  for (float& f : v) {
    COOP_READ(c.f32(f));
    if (!std::isfinite(f)) return Error::bad_value;
  }
  return Error::none;
}

Error decode_component(SampleComponent id, Reader& c, PlayerSample& m, bool& known) {
  known = true;
  switch (id) {
    case SampleComponent::time:
      COOP_READ(c.u64(m.time.server_time_us));
      COOP_READ(c.u32(m.time.sequence));
      return Error::none;
    case SampleComponent::position:
      return read_floats(c, m.position.emplace());
    case SampleComponent::velocity:
      return read_floats(c, m.velocity.emplace());
    case SampleComponent::rotation:
      return read_floats(c, m.rotation.emplace());
    case SampleComponent::scene:
      return c.str(m.scene.emplace(), kMaxSceneChars);
    case SampleComponent::age: {
      std::uint8_t v = 0;
      COOP_READ(c.u8(v));
      if (v > 1) return Error::bad_value;
      m.age = static_cast<Age>(v);
      return Error::none;
    }
    case SampleComponent::animation: {
      auto& a = m.animation.emplace();
      COOP_TRY(c.str(a.name, kMaxAnimationChars));
      COOP_READ(c.f32(a.frame));
      COOP_READ(c.f32(a.rate));
      if (!std::isfinite(a.frame) || !std::isfinite(a.rate)) return Error::bad_value;
      return Error::none;
    }
    case SampleComponent::as_vars: {
      // Row 324: as_ints may come first; its values are kept (row 380: as_move's too).
      auto ints = m.as_vars ? m.as_vars->ints : std::nullopt;
      auto move = m.as_vars ? m.as_vars->move : std::nullopt;
      auto& v = m.as_vars.emplace();
      v.ints = ints;
      v.move = move;
      COOP_READ(c.f32(v.left_stick_length));
      COOP_READ(c.f32(v.linear_vel_xz));
      COOP_READ(c.f32(v.xz_speed));
      COOP_READ(c.u8(v.bits));
      if (!std::isfinite(v.left_stick_length) || !std::isfinite(v.linear_vel_xz) || !std::isfinite(v.xz_speed)) {
        return Error::bad_value;
      }
      return Error::none;
    }
    case SampleComponent::as_ints: {
      // One s32 per kAsVarIntNames entry; a newer build's further names are read and dropped.
      // carry-walk-fable-4: an older build sends fewer (the first names only): the rest stay kAsVarIntUnsent.
      if (c.left() % 4 != 0 || c.left() < 4) return Error::bad_length;
      std::array<std::int32_t, kAsVarIntNames.size()> ints{};
      ints.fill(kAsVarIntUnsent);
      for (auto& v : ints) {
        if (c.left() == 0) break;
        std::uint32_t raw = 0;
        COOP_READ(c.u32(raw));
        v = static_cast<std::int32_t>(raw);
      }
      while (c.left() != 0) {
        std::uint32_t skip = 0;
        COOP_READ(c.u32(skip));
      }
      if (!m.as_vars) m.as_vars.emplace();
      m.as_vars->ints = ints;
      return Error::none;
    }
    case SampleComponent::as_move: {
      // Row 380: a count, one f32 per name (kAsVarMoveFloatNames; a newer build's further ones are read and
      // dropped), then the bools' u32.
      std::uint8_t count = 0;
      COOP_READ(c.u8(count));
      if (count < kAsVarMoveFloatNames.size() || c.left() != 4u * count + 4u) return Error::bad_length;
      AsMove move;
      for (std::size_t i = 0; i < count; ++i) {
        float f = 0.0f;
        COOP_READ(c.f32(f));
        if (!std::isfinite(f)) return Error::bad_value;
        if (i < move.f.size()) move.f[i] = f;
      }
      COOP_READ(c.u32(move.bits));
      if (!m.as_vars) m.as_vars.emplace();
      m.as_vars->move = move;
      return Error::none;
    }
    case SampleComponent::shield_state:
      COOP_READ(c.u32(m.shield_state.emplace()));
      return Error::none;
    case SampleComponent::guard_state:
      COOP_READ(c.u8(m.guard_state.emplace()));
      // Bits this build does not know are dropped, not refused: a later build may add some under no bump, and a
      // refusal here (game or server) would drop that player's whole sample.
      *m.guard_state &= kGuardStateBits;
      return Error::none;
    case SampleComponent::status:  // design-enemy-status-looks P2
      return read_status(c, m.status);
  }
  known = false;
  return Error::none;
}

Error decode_body(Reader& r, PlayerSample& m) {
  m = PlayerSample{};
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;

  std::uint32_t seen = 0;  // bit per known component id
  while (r.left() > 0) {
    std::uint16_t id = 0;
    std::uint16_t length = 0;
    COOP_READ(r.u16(id));
    COOP_READ(r.u16(length));
    std::span<const std::uint8_t> data;
    if (!r.take(length, data)) return Error::bad_length;

    const bool may_be_known = id >= 1 && id <= 31;
    if (may_be_known && (seen & (1u << id))) return Error::duplicate_component;

    Reader c(data);
    bool known = false;
    const Error e = decode_component(static_cast<SampleComponent>(id), c, m, known);
    if (!known) continue;  // unknown component: skipped by its length
    // A known component's fields running past its length means its length
    // is wrong, not that the message was cut short.
    if (e == Error::truncated) return Error::bad_length;
    if (e != Error::none) return e;
    if (c.left() != 0) return Error::bad_length;
    seen |= 1u << id;
  }
  if (!(seen & (1u << static_cast<unsigned>(SampleComponent::time)))) {
    return Error::missing_component;
  }
  return Error::none;
}

Error decode_body(Reader& r, TestPayload& m) {
  COOP_READ(r.u32(m.sequence));
  std::span<const std::uint8_t> rest;
  r.take(r.left(), rest);
  m.filler.assign(rest.begin(), rest.end());
  return Error::none;
}

Error decode_body(Reader& r, JoinPartner& m) {
  m = JoinPartner{};
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_READ(r.u8(m.other_player));
  if (!valid_player(m.other_player) || m.other_player == m.player_number) {
    return Error::bad_value;
  }
  COOP_READ(r.u16(m.request_id));
  std::uint8_t kind = 0;
  COOP_READ(r.u8(kind));
  switch (static_cast<JoinKind>(kind)) {
    case JoinKind::request:
      break;
    case JoinKind::accept: {
      auto& t = m.target.emplace();
      COOP_TRY(r.str(t.scene, kMaxSceneChars));
      if (t.scene.empty()) return Error::bad_value;
      COOP_TRY(read_floats(r, t.position));
      COOP_TRY(read_floats(r, t.rotation));
      break;
    }
    case JoinKind::refuse: {
      std::uint8_t v = 0;
      COOP_READ(r.u8(v));
      m.reason = static_cast<JoinRefuseReason>(v);
      break;
    }
    default:
      return Error::bad_value;  // the rest of the body cannot be read
  }
  m.kind = static_cast<JoinKind>(kind);
  return Error::none;
}

Error read_flags(Reader& r, std::vector<FlagEntry>& flags, std::size_t min_count,
                 Deltas deltas) {
  std::uint16_t count = 0;
  COOP_READ(r.u16(count));
  if (count > kMaxFlagEntries || count < min_count) return Error::bad_value;
  if (r.left() < count * kFlagEntrySize) return Error::truncated;
  flags.resize(count);
  for (auto& e : flags) {
    std::uint8_t key_kind = 0;
    std::uint8_t kind = 0;
    COOP_READ(r.u8(key_kind));
    switch (static_cast<FlagKeyKind>(key_kind)) {
      case FlagKeyKind::named:
        COOP_READ(r.u32(e.key.hash));
        COOP_READ(r.u16(e.key.index));
        break;
      case FlagKeyKind::key64:
        e.key.kind = FlagKeyKind::key64;
        COOP_READ(r.u64(e.key.key));
        COOP_READ(r.u32(e.key.table));
        break;
      default:
        return Error::bad_value;  // the rest of the list cannot be read
    }
    COOP_READ(r.u8(kind));
    COOP_READ(r.u32(e.value));
    e.kind = static_cast<FlagKind>(kind);
    COOP_TRY(check_flag(e));
    COOP_TRY(check_delta(e, deltas));
  }
  if (has_duplicate(flags)) return Error::bad_value;
  return Error::none;
}

Error decode_body(Reader& r, FlagSet& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  return read_flags(r, m.flags, 1, Deltas::allowed);
}

Error decode_body(Reader& r, FlagState& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  return read_flags(r, m.flags, 1, Deltas::refused);
}

Error decode_body(Reader& r, FlagReset& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_READ(r.u32(m.load));
  return read_flags(r, m.flags, 1, Deltas::refused);
}

Error decode_body(Reader& r, FlagLoad& m) {
  COOP_READ(r.u32(m.room));
  COOP_READ(r.u32(m.load));
  return Error::none;
}

// One entry, written as a flag list of one.
Error read_one_flag(Reader& r, FlagEntry& entry) {
  std::vector<FlagEntry> one;
  COOP_TRY(read_flags(r, one, 1, Deltas::allowed));
  if (one.size() != 1) return Error::bad_value;
  entry = one.front();
  return Error::none;
}

Error decode_body(Reader& r, FlagDelta& m) {
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u64(m.stream));
  COOP_READ(r.u32(m.seq));
  COOP_READ(r.u32(m.load));
  COOP_TRY(read_one_flag(r, m.entry));
  return check_flag_delta(m);
}

Error decode_body(Reader& r, FlagDeltaAck& m) {
  COOP_READ(r.u8(m.to_player));
  COOP_READ(r.u64(m.stream));
  COOP_READ(r.u32(m.seq));
  COOP_TRY(read_one_flag(r, m.entry));
  return check_flag_delta_ack(m);
}

Error decode_body(Reader& r, SaveAsk& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  return Error::none;
}

Error decode_body(Reader& r, SavePart& m) {
  std::uint8_t reason = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.to_player));
  COOP_READ(r.u32(m.transfer_id));
  COOP_READ(r.u8(reason));
  COOP_READ(r.u32(m.total_size));
  COOP_READ(r.u32(m.crc32));
  COOP_READ(r.u16(m.index));
  COOP_READ(r.u16(m.count));
  m.reason = static_cast<SaveReason>(reason);
  std::span<const std::uint8_t> rest;
  r.take(r.left(), rest);
  m.data.assign(rest.begin(), rest.end());
  return valid_save_part(m) ? Error::none : Error::bad_value;
}

Error decode_body(Reader& r, SaveOffer& m) {
  std::uint8_t led = 0;
  std::uint8_t gold_own = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u32(m.offer_id));
  COOP_READ(r.u64(m.game_id));
  COOP_READ(r.u32(m.age_s));
  COOP_READ(r.u32(m.total_size));
  COOP_READ(r.u32(m.crc32));
  COOP_READ(r.u32(m.base_crc32));
  COOP_READ(r.u8(led));
  COOP_READ(r.u8(gold_own));
  if (led > 1 || gold_own > 1) return Error::bad_value;
  m.led = led != 0;
  m.gold_own = gold_own != 0;
  return valid_save_offer(m) ? Error::none : Error::bad_value;
}

Error decode_body(Reader& r, SaveOfferAnswer& m) {
  std::uint8_t answer = 0;
  COOP_READ(r.u8(m.to_player));
  COOP_READ(r.u32(m.offer_id));
  COOP_READ(r.u8(answer));
  m.answer = static_cast<SaveAnswer>(answer);
  return valid_save_offer_answer(m) ? Error::none : Error::bad_value;
}

Error decode_body(Reader& r, FlagOrigin& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player(m.player_number)) return Error::bad_value;
  return read_flags(r, m.flags, 1, Deltas::allowed);
}

Error decode_body(Reader& r, FlagSnapshot& m) {
  COOP_READ(r.u16(m.part));
  COOP_READ(r.u16(m.part_count));
  if (m.part_count == 0 || m.part >= m.part_count) return Error::bad_value;
  return read_flags(r, m.flags, 0, Deltas::refused);
}

Error decode_body(Reader& r, Host& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player(m.player_number)) return Error::bad_value;
  return Error::none;
}

Error decode_body(Reader& r, PlayerEquip& m) {
  m = PlayerEquip{};
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;

  std::uint32_t seen = 0;  // bit per known component id
  while (r.left() > 0) {
    std::uint16_t id = 0;
    std::uint16_t length = 0;
    COOP_READ(r.u16(id));
    COOP_READ(r.u16(length));
    std::span<const std::uint8_t> data;
    if (!r.take(length, data)) return Error::bad_length;

    Reader c(data);
    std::optional<std::string>* name = nullptr;
    for (const EquipName& n : kEquipNames) {
      if (static_cast<std::uint16_t>(n.id) == id) name = &(m.equipment.*n.field);
    }
    const bool is_drawn = id == static_cast<std::uint16_t>(EquipComponent::drawn);
    const bool is_color = id == static_cast<std::uint16_t>(EquipComponent::color);
    const bool is_lit = id == static_cast<std::uint16_t>(EquipComponent::lit);
    const bool is_item = id == static_cast<std::uint16_t>(EquipComponent::item);
    const bool is_look = id == static_cast<std::uint16_t>(EquipComponent::look);
    const bool is_aura = id == static_cast<std::uint16_t>(EquipComponent::aura);
    if (name == nullptr && !is_drawn && !is_color && !is_lit && !is_item && !is_look && !is_aura) continue;  // unknown: skipped by its length
    if (seen & (1u << id)) return Error::duplicate_component;
    seen |= 1u << id;

    Error e = Error::none;
    if (name != nullptr) {
      e = c.str(name->emplace(), kMaxEquipNameChars);
    } else if (is_color) {
      std::uint8_t red = 0, green = 0, blue = 0;
      e = c.u8(red) && c.u8(green) && c.u8(blue) ? Error::none : Error::truncated;
      m.equipment.color = (std::uint32_t{red} << 16) | (std::uint32_t{green} << 8) | blue;
    } else if (is_item) {
      std::uint32_t item = 0;
      e = c.u32(item) ? Error::none : Error::truncated;
      m.equipment.item = static_cast<std::int32_t>(item);
    } else if (is_look) {
      std::uint32_t look = 0;
      e = c.u32(look) ? Error::none : Error::truncated;
      m.equipment.look = look;
    } else if (is_aura) {
      std::uint16_t aura = 0;
      e = c.u16(aura) ? Error::none : Error::truncated;
      m.equipment.aura = aura;
    } else {
      std::uint8_t bits = 0;
      e = c.u8(bits) ? Error::none : Error::truncated;
      (is_lit ? m.equipment.lit : m.equipment.drawn) = bits;
    }
    // A known component's fields running past its length means its length
    // is wrong, not that the message was cut short.
    if (e == Error::truncated) return Error::bad_length;
    if (e != Error::none) return e;
    if (c.left() != 0) return Error::bad_length;
  }
  return Error::none;
}

// ---------------------------------------------------------------- objects: decode

Error read_object_id(Reader& r, ObjectId& id) {
  std::uint8_t kind = 0;
  COOP_READ(r.u8(kind));
  COOP_READ(r.u8(id.maker));
  COOP_READ(r.u64(id.value));
  if (kind > 1) return Error::bad_value;
  id.kind = static_cast<ObjectKind>(kind);
  return check_object_id(id);
}

// A boss's action (write_boss_action): verb, slot, flags, the mask byte, then
// the places and the extra pair the mask names.
Error read_boss_action(Reader& c, BossAction& a) {
  std::uint32_t verb = 0;
  std::uint32_t slot = 0;
  std::uint8_t mask = 0;
  COOP_READ(c.u32(verb));
  COOP_READ(c.u32(slot));
  COOP_READ(c.u16(a.flags));
  COOP_READ(c.u8(mask));
  if (mask > 0x1f) return Error::bad_value;
  a.verb = static_cast<std::int32_t>(verb);
  a.slot = static_cast<std::int32_t>(slot);
  for (std::size_t i = 0; i < a.places.size(); ++i) {
    if (mask & (1u << i)) COOP_TRY(read_floats(c, a.places[i].emplace()));
  }
  if (mask & (1u << 3)) COOP_TRY(read_floats(c, a.extra.emplace()));
  a.changed = (mask & (1u << 4)) != 0;
  return Error::none;
}

Error read_keyed(Reader& c, KeyedValues& k) {
  std::uint8_t mode = 0;
  std::uint16_t count = 0;
  COOP_READ(c.u8(mode));
  COOP_READ(c.u16(count));
  if (mode > 1 || count > kMaxKeyedValues) return Error::bad_value;
  k.full = mode == 1;
  if (c.left() < std::size_t{count} * 13) return Error::truncated;
  k.values.reserve(count);
  for (std::uint16_t i = 0; i < count; ++i) {
    KeyedValue& v = k.values.emplace_back();
    std::uint8_t type = 0;
    COOP_READ(c.u64(v.owner));
    COOP_READ(c.u32(v.name));
    COOP_READ(c.u8(type));
    switch (type) {
      case 0: v.value = KeyedRemove{}; break;
      case 1: {
        std::uint32_t word = 0;
        COOP_READ(c.u32(word));
        v.value = static_cast<std::int32_t>(word);
        break;
      }
      case 2: {
        float f = 0;
        COOP_READ(c.f32(f));
        v.value = f;
        break;
      }
      case 3: COOP_TRY(read_floats(c, v.value.emplace<Vec3>())); break;
      case 4: COOP_READ(c.u64(v.value.emplace<std::uint64_t>())); break;
      default: return Error::bad_value;
    }
    if (i > 0 && !keyed_before(k.values[i - 1], v)) return Error::bad_value;
    COOP_TRY(check_keyed_value(v, k.full));
  }
  return Error::none;
}

Error read_shooter_body(Reader& c, BossShooterBody& o) {
  std::uint8_t kind = 0;
  std::uint8_t values = 0;
  COOP_READ(c.u32(o.seq));
  COOP_READ(c.u8(kind));
  COOP_READ(c.u8(o.cls));
  o.kind = static_cast<BossShooterKind>(kind);
  const std::optional<std::size_t> plain = ShooterPlainBytes(o.kind, o.cls);
  if (!plain) return Error::bad_value;
  COOP_TRY(c.str(o.name, kMaxShooterBodyName));
  o.plain.resize(*plain);
  for (std::uint8_t& v : o.plain) COOP_READ(c.u8(v));
  COOP_READ(c.u8(values));
  if (values > kMaxShooterBodyValues) return Error::bad_value;
  for (std::uint8_t k = 0; k < values; ++k) {
    ShooterValue& v = o.list.emplace_back();
    std::uint8_t type = 0;
    COOP_READ(c.u8(type));
    if (type < 2 || type > 5) return Error::bad_value;
    v.type = static_cast<ShooterValueType>(type);
    COOP_TRY(c.str(v.name, kMaxShooterBodyValueName));
    for (std::size_t n = 0; n < ShooterValueBytes(v.type); ++n) COOP_READ(c.u8(v.value[n]));
  }
  return Error::none;
}

Error decode_component(ObjectComponent id, Reader& c, ObjectState& s, bool& known) {
  known = true;
  switch (id) {
    case ObjectComponent::time:
      COOP_READ(c.u64(s.time.server_time_us));
      COOP_READ(c.u32(s.time.sequence));
      return Error::none;
    case ObjectComponent::position:
      return read_floats(c, s.position.emplace());
    case ObjectComponent::velocity:
      return read_floats(c, s.velocity.emplace());
    case ObjectComponent::rotation:
      return read_floats(c, s.rotation.emplace());
    case ObjectComponent::animation: {
      auto& a = s.animation.emplace();
      COOP_TRY(c.str(a.name, kMaxAnimationChars));
      COOP_READ(c.f32(a.frame));
      COOP_READ(c.f32(a.rate));
      if (!std::isfinite(a.frame) || !std::isfinite(a.rate)) return Error::bad_value;
      return Error::none;
    }
    case ObjectComponent::life: {
      std::uint32_t life = 0;
      std::uint32_t max = 0;
      COOP_READ(c.u32(life));
      COOP_READ(c.u32(max));
      s.life = ObjectLife{static_cast<std::int32_t>(life), static_cast<std::int32_t>(max)};
      return Error::none;
    }
    case ObjectComponent::fuse:
      COOP_READ(c.f32(s.fuse.emplace()));
      return std::isfinite(*s.fuse) ? Error::none : Error::bad_value;
    case ObjectComponent::state:
      COOP_READ(c.u8(s.state.emplace()));
      return Error::none;
    case ObjectComponent::slots: {
      std::uint8_t count = 0;
      COOP_READ(c.u8(count));
      if (count > kMaxObjectSlots) return Error::bad_value;
      auto& slots = s.slots.emplace();
      slots.resize(count);
      std::uint32_t seen = 0;
      for (SlotAnimation& a : slots) {
        COOP_READ(c.u8(a.slot));
        if (a.slot < 1 || a.slot > kMaxSlotIndex || (seen & (1u << a.slot))) return Error::bad_value;
        seen |= 1u << a.slot;
        COOP_TRY(c.str(a.animation.name, kMaxAnimationChars));
        COOP_READ(c.f32(a.animation.frame));
        COOP_READ(c.f32(a.animation.rate));
        if (!std::isfinite(a.animation.frame) || !std::isfinite(a.animation.rate)) {
          return Error::bad_value;
        }
      }
      return Error::none;
    }
    case ObjectComponent::hit: {
      ObjectHit& h = s.hit.emplace();
      COOP_READ(c.u32(h.seq));
      if (h.seq == 0) return Error::bad_value;
      for (std::uint32_t& word : h.record) COOP_READ(c.u32(word));
      return Error::none;
    }
    case ObjectComponent::orders:
      return read_orders(c, s.orders.emplace());
    case ObjectComponent::aim: {  // design-boss-target-steer-0142 P1
      BossAim& a = s.aim.emplace();
      std::uint8_t count = 0;
      COOP_READ(c.u8(a.player));
      COOP_READ(c.u8(count));
      if (a.player > kMaxPlayers || count > kMaxBossAimHits) return Error::bad_value;
      std::uint32_t before = 0;
      for (std::uint8_t i = 0; i < count; ++i) {
        BossAimHit& h = a.hits.emplace_back();
        std::uint32_t quarters = 0;
        COOP_READ(c.u32(h.seq));
        COOP_READ(c.u8(h.player));
        COOP_READ(c.u32(quarters));
        h.quarters = static_cast<std::int32_t>(quarters);
        COOP_TRY(read_floats(c, h.at));
        if (h.seq <= before || h.player < 1 || h.player > kMaxPlayers || h.quarters < 0 ||
            h.quarters > kMaxBossAimQuarters) {
          return Error::bad_value;
        }
        before = h.seq;
      }
      return Error::none;
    }
    case ObjectComponent::ask: {  // design-boss-event-flag-0142 P1
      BossAskMark& a = s.ask.emplace();
      COOP_READ(c.u32(a.seq));
      return a.seq == 0 ? Error::bad_value : Error::none;
    }
    case ObjectComponent::part_orders: {  // design-boss-part-targets S4
      BossPartOrders& p = s.part_orders.emplace();
      std::uint8_t count = 0;
      COOP_READ(c.u8(count));
      if (count > kMaxBossPartOrders) return Error::bad_value;
      std::array<bool, 256> seen{};
      for (std::uint8_t i = 0; i < count; ++i) {
        BossPartOrder& part = p.parts.emplace_back();
        COOP_READ(c.u8(part.to));
        if (std::exchange(seen[part.to], true)) return Error::bad_value;
        COOP_TRY(read_orders(c, part.orders));
      }
      return Error::none;
    }
    case ObjectComponent::rally_done:  // the final rally volley
      COOP_READ(c.u16(s.rally_done.emplace()));
      return Error::none;
    case ObjectComponent::guard:  // design-boss-owner-model-0144 P2
      COOP_READ(c.u8(s.guard.emplace()));
      return Error::none;
    case ObjectComponent::slot: {  // design-child-ids-0142 P1
      ObjectSlot& slot = s.slot.emplace();
      COOP_TRY(read_object_id(c, slot.maker));
      COOP_READ(c.u32(slot.holder));
      COOP_READ(c.u8(slot.item));
      return Error::none;
    }
    case ObjectComponent::status:  // design-enemy-status-looks P1
      return read_status(c, s.status);
    case ObjectComponent::look: {
      // Row 344: a u8 mask, one f32 for each bit set (lowest first). Row 349: bits 2-5 the hurt flash, 6-7 the
      // damage look (a row-344 build skipped them by their f32s).
      ObjectLook& l = s.look.emplace();
      std::uint8_t mask = 0;
      COOP_READ(c.u8(mask));
      for (unsigned bit = 0; bit < 8; ++bit) {
        if (!(mask & (1u << bit))) continue;
        float v = 0.0f;
        COOP_READ(c.f32(v));
        if (!std::isfinite(v)) return Error::bad_value;
        if (bit == 0) l.stun = v;
        if (bit == 1) l.stun_shown = v;
        if (bit >= 2 && bit <= 5) l.hurt[bit - 2] = v;
        if (bit == 6) l.damage = v;
        if (bit == 7) l.damage_shown = v;
      }
      return Error::none;
    }
    case ObjectComponent::shooter: {
      BossShooterCalls& b = s.shooter.emplace();
      std::uint8_t count = 0;
      COOP_READ(c.u32(b.seq));
      COOP_READ(c.u8(count));
      if (count > kMaxBossShooterCalls) return Error::bad_value;
      std::uint32_t before = 0;
      for (std::uint8_t i = 0; i < count; ++i) {
        BossShooterCall& o = b.recent.emplace_back();
        std::uint8_t kind = 0;
        std::uint32_t asked = 0;
        std::uint32_t index = 0;
        COOP_READ(c.u32(o.seq));
        COOP_READ(c.u8(kind));
        COOP_READ(c.u32(o.key));
        COOP_READ(c.u32(asked));
        COOP_READ(c.u32(index));
        if (o.seq == 0 || o.seq <= before || o.seq > b.seq || kind < 1 || kind > 4) return Error::bad_value;
        before = o.seq;
        o.kind = static_cast<BossShooterKind>(kind);
        o.asked = static_cast<std::int32_t>(asked);
        o.index = static_cast<std::int32_t>(index);
        for (std::size_t k = 0; k < BossShooterTailOnWire(o.kind); ++k) COOP_READ(c.u8(o.tail[k]));
      }
      return Error::none;
    }
    case ObjectComponent::aim_kinds:  // read_object_state reads it (it needs component 35's hits)
      known = false;
      return Error::none;
    case ObjectComponent::anim_plays: {  // design-boss-copy-smooth-0151 S1
      std::uint8_t count = 0;
      COOP_READ(c.u8(count));
      if (count == 0 || count > 1 + kMaxObjectSlots) return Error::bad_value;
      auto& plays = s.anim_plays.emplace(count);
      for (std::uint8_t& n : plays) COOP_READ(c.u8(n));
      return Error::none;
    }
    case ObjectComponent::actor:  // fix-brain-root-null-c9a58-0152
      COOP_READ(c.u32(s.actor.emplace()));
      return *s.actor != 0 ? Error::none : Error::bad_value;
    case ObjectComponent::shot_look:  // design-trial-weapon-looks-0144 P5
      COOP_READ(c.u8(s.shot_look.emplace()));
      return *s.shot_look <= 0x0f ? Error::none : Error::bad_value;
    case ObjectComponent::look_ik: {  // fix-twinrova-beam
      BossLookIk& l = s.look_ik.emplace();
      std::uint8_t count = 0;
      COOP_READ(c.u8(count));
      if (count > kMaxLookIkSlots) return Error::bad_value;
      for (std::uint8_t i = 0; i < count; ++i) {
        LookIkSlot& o = l.slots.emplace_back();
        std::uint8_t active = 0;
        COOP_READ(c.u32(o.controller));
        COOP_READ(c.u32(o.variation));
        COOP_READ(c.u32(o.word));
        for (float& v : o.at) COOP_READ(c.f32(v));
        for (float& v : o.offset) COOP_READ(c.f32(v));
        COOP_READ(c.u8(o.index));
        COOP_READ(c.u8(active));
        COOP_READ(c.u8(o.mode));
        if (active > 1) return Error::bad_value;
        o.active = active == 1;
      }
      return check_look_ik(l);
    }
    case ObjectComponent::shooter_body: {  // design-ganon-copy-shots-0144
      BossShooterBodies& b = s.shooter_body.emplace();
      std::uint8_t count = 0;
      COOP_READ(c.u8(count));
      if (count > kMaxBossShooterCalls) return Error::bad_value;
      for (std::uint8_t i = 0; i < count; ++i) {
        BossShooterBody& o = b.recent.emplace_back();
        COOP_TRY(read_shooter_body(c, o));
      }
      return check_shooter_bodies(b);
    }
    case ObjectComponent::shot_fields: {  // fix-twinrova-field
      ShotFields& b = s.shot_fields.emplace();
      std::uint8_t count = 0;
      COOP_READ(c.u32(b.seq));
      COOP_READ(c.u8(count));
      if (count > kMaxShotFields) return Error::bad_value;
      for (std::uint8_t i = 0; i < count; ++i) {
        ShotField& f = b.recent.emplace_back();
        std::uint32_t index = 0;
        COOP_READ(c.u32(f.shot_key));
        COOP_READ(c.u32(index));
        f.shot_index = static_cast<std::int32_t>(index);
        for (std::uint8_t& v : f.tail) COOP_READ(c.u8(v));
        COOP_TRY(read_shooter_body(c, f.shoot));
        f.seq = f.shoot.seq;
      }
      COOP_READ(c.u8(count));
      if (count > kMaxLiveShotFields) return Error::bad_value;
      for (std::uint8_t i = 0; i < count; ++i) COOP_READ(c.u32(b.live.emplace_back()));
      return check_shot_fields(b);
    }
    case ObjectComponent::shots: {
      BossShots& b = s.shots.emplace();
      std::uint8_t count = 0;
      COOP_READ(c.u32(b.seq));
      COOP_READ(c.u8(count));
      if (count > kMaxBossShots) return Error::bad_value;
      std::uint32_t before = 0;
      for (std::uint8_t i = 0; i < count; ++i) {
        BossShot& o = b.recent.emplace_back();
        COOP_READ(c.u32(o.seq));
        COOP_TRY(c.str(o.name, kMaxBossShotChars));
        for (float& f : o.position) COOP_READ(c.f32(f));
        if (o.seq == 0 || o.seq <= before || o.seq > b.seq || !ValidShotName(o.name) || !all_finite(o.position)) {
          return Error::bad_value;
        }
        before = o.seq;
      }
      return Error::none;
    }
    case ObjectComponent::variants: {
      BossVariants& b = s.variants.emplace();
      std::uint8_t count = 0;
      COOP_READ(c.u8(count));
      if (count > kMaxBossVariants) return Error::bad_value;
      std::uint32_t before = 0;
      for (std::uint8_t i = 0; i < count; ++i) {
        BossVariant& v = b.recent.emplace_back();
        COOP_READ(c.u32(v.seq));
        COOP_TRY(c.str(v.name, kMaxBossVariantChars));
        if (v.seq == 0 || v.seq <= before || !ValidVariantName(v.name)) return Error::bad_value;
        std::uint8_t mask = 0;
        COOP_READ(c.u8(mask));
        if (mask > 0x7 || (mask != 0 && v.name.empty())) return Error::bad_value;
        for (std::size_t k = 0; k < v.places.size(); ++k) {
          if (mask & (1u << k)) {
            COOP_TRY(read_floats(c, v.places[k].emplace()));
            if (!all_finite(*v.places[k])) return Error::bad_value;
          }
        }
        COOP_READ(c.u32(v.kind));
        before = v.seq;
      }
      return Error::none;
    }
    case ObjectComponent::brain:
      return read_keyed(c, s.brain.emplace());
    case ObjectComponent::plugs:
      return read_keyed(c, s.plugs.emplace());
    case ObjectComponent::clocks:
      return read_keyed(c, s.clocks.emplace());
    case ObjectComponent::events:
      return read_keyed(c, s.events.emplace());
    case ObjectComponent::strike: {
      ObjectStrike& k = s.strike.emplace();
      COOP_READ(c.u32(k.seq));
      if (k.seq == 0) return Error::bad_value;
      for (std::uint32_t& word : k.kind) COOP_READ(c.u32(word));
      return Error::none;
    }
    case ObjectComponent::bsa: {
      BossBsa& b = s.bsa.emplace();
      std::uint32_t verb = 0;
      std::uint8_t has_action = 0;
      std::uint8_t count = 0;
      COOP_READ(c.u32(b.seq));
      COOP_READ(c.u32(verb));
      COOP_READ(c.u8(has_action));
      if (has_action > 1) return Error::bad_value;
      b.brain_verb = static_cast<std::int32_t>(verb);
      if (has_action != 0) COOP_TRY(read_boss_action(c, b.action.emplace()));
      COOP_READ(c.u8(count));
      if (count > kMaxBossChanges) return Error::bad_value;
      std::uint32_t before = 0;
      for (std::uint8_t i = 0; i < count; ++i) {
        BossChange& change = b.recent.emplace_back();
        std::uint8_t kind = 0;
        COOP_READ(c.u32(change.seq));
        COOP_READ(c.u8(kind));
        if (change.seq == 0 || change.seq <= before || change.seq > b.seq || kind > 1) return Error::bad_value;
        before = change.seq;
        if (kind == 0) {
          std::uint8_t force = 0;
          COOP_READ(c.u32(verb));
          COOP_READ(c.u8(force));
          if (force > 1) return Error::bad_value;
          change.what = BossBrain{static_cast<std::int32_t>(verb), force != 0};
        } else {
          COOP_TRY(read_boss_action(c, change.what.emplace<BossAction>()));
        }
      }
      return Error::none;
    }
  }
  known = false;
  return Error::none;
}

// The rest of the body: components, as in PLAYER_SAMPLE. time is required.
Error read_object_state(Reader& r, ObjectState& s) {
  s = ObjectState{};
  std::uint64_t seen = 0;  // bit per known component id (32, part_orders, is the first over 31)
  // fix-boss-target-t2-0151: component 42's kinds, put on component 35's hits once both are read (any order).
  std::vector<std::pair<std::uint32_t, std::array<std::uint32_t, kStrikeKindWords>>> aim_kinds;
  while (r.left() > 0) {
    std::uint16_t id = 0;
    std::uint16_t length = 0;
    COOP_READ(r.u16(id));
    COOP_READ(r.u16(length));
    std::span<const std::uint8_t> data;
    if (!r.take(length, data)) return Error::bad_length;
    const bool may_be_known = id >= 1 && id <= 63;
    if (may_be_known && (seen & (std::uint64_t{1} << id))) return Error::duplicate_component;
    Reader c(data);
    if (id == static_cast<std::uint16_t>(ObjectComponent::aim_kinds)) {
      std::uint8_t count = 0;
      if (!c.u8(count)) return Error::bad_length;
      if (count == 0 || count > kMaxBossAimHits) return Error::bad_value;
      std::uint32_t before = 0;
      for (std::uint8_t i = 0; i < count; ++i) {
        auto& [seq, kind] = aim_kinds.emplace_back();
        if (!c.u32(seq)) return Error::bad_length;
        for (std::uint32_t& word : kind) {
          if (!c.u32(word)) return Error::bad_length;
        }
        if (seq == 0 || seq <= before) return Error::bad_value;
        before = seq;
      }
      if (c.left() != 0) return Error::bad_length;
      seen |= std::uint64_t{1} << id;
      continue;
    }
    bool known = false;
    const Error e = decode_component(static_cast<ObjectComponent>(id), c, s, known);
    if (!known) continue;  // unknown component: skipped by its length
    if (e == Error::truncated) return Error::bad_length;
    if (e != Error::none) return e;
    if (c.left() != 0) return Error::bad_length;
    seen |= std::uint64_t{1} << id;
  }
  if (!(seen & (std::uint64_t{1} << static_cast<unsigned>(ObjectComponent::time)))) {
    return Error::missing_component;
  }
  if (!aim_kinds.empty()) {  // a kind for a hit not in `aim` (or no `aim`) is refused
    if (!s.aim) return Error::bad_value;
    for (const auto& [seq, kind] : aim_kinds) {
      const auto it =
          std::find_if(s.aim->hits.begin(), s.aim->hits.end(), [seq](const BossAimHit& h) { return h.seq == seq; });
      if (it == s.aim->hits.end()) return Error::bad_value;
      it->kind = kind;
    }
  }
  return Error::none;
}

Error decode_body(Reader& r, ObjectPresent& m) {
  m = ObjectPresent{};
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  std::uint16_t count = 0;
  COOP_READ(r.u16(count));
  if (count > kMaxPresentObjects) return Error::bad_value;
  if (r.left() < std::size_t{count} * 11) return Error::truncated;
  m.objects.resize(count);
  for (ObjectPresence& o : m.objects) {
    COOP_TRY(read_object_id(r, o.id));
    COOP_READ(r.u8(o.flags));
  }
  if (has_duplicate_id(m.objects)) return Error::bad_value;
  return Error::none;
}

Error decode_body(Reader& r, FishLure& m) {
  m = FishLure{};
  COOP_READ(r.u8(m.player_number));
  std::uint16_t count = 0;
  COOP_READ(r.u16(count));
  if (count > kMaxFishLures) return Error::bad_value;
  if (r.left() < std::size_t{count} * 13) return Error::truncated;
  m.fish.resize(count);
  for (FishLureEntry& e : m.fish) {
    COOP_TRY(read_object_id(r, e.id));
    COOP_READ(r.u16(e.distance_cm));
    COOP_READ(r.u8(e.flags));
  }
  return check_fish_lure(m);
}

Error decode_body(Reader& r, ObjectGroup& m) {
  m = ObjectGroup{};
  COOP_READ(r.u8(m.player_number));
  std::uint16_t count = 0;
  COOP_READ(r.u16(count));
  if (count == 0 || count > kMaxGroupEntries) return Error::bad_value;
  if (r.left() < std::size_t{count} * 21) return Error::truncated;
  m.entries.resize(count);
  for (ObjectGroupEntry& e : m.entries) {
    COOP_TRY(read_object_id(r, e.member));
    COOP_TRY(read_object_id(r, e.root));
    COOP_READ(r.u8(e.flags));
  }
  return check_group(m);
}

Error decode_body(Reader& r, ObjectOwner& m) {
  COOP_TRY(read_object_id(r, m.id));
  COOP_READ(r.u8(m.owner));
  COOP_READ(r.u16(m.epoch));
  COOP_READ(r.u32(m.group));
  if (!valid_player_or_self(m.owner)) return Error::bad_value;
  return Error::none;
}

Error decode_body(Reader& r, HandoverAsk& m) {
  COOP_TRY(read_object_id(r, m.id));
  COOP_READ(r.u16(m.epoch));
  COOP_READ(r.u8(m.to_player));
  if (!valid_player(m.to_player)) return Error::bad_value;
  return Error::none;
}

Error decode_body(Reader& r, HandoverState& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(read_object_id(r, m.id));
  COOP_READ(r.u16(m.epoch));
  return read_object_state(r, m.state);
}

Error decode_body(Reader& r, ObjectSpawn& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(read_object_id(r, m.id));
  COOP_TRY(r.str(m.actor, kMaxActorNameChars));
  if (m.actor.empty()) return Error::bad_value;
  COOP_READ(r.u8(m.flags));
  return read_object_state(r, m.state);
}

Error decode_body(Reader& r, ObjectSample& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(read_object_id(r, m.id));
  COOP_READ(r.u16(m.epoch));
  return read_object_state(r, m.state);
}

Error decode_body(Reader& r, ObjectRemove& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(read_object_id(r, m.id));
  COOP_READ(r.u16(m.epoch));
  std::uint8_t reason = 0;
  COOP_READ(r.u8(reason));
  if (reason > static_cast<std::uint8_t>(RemoveReason::picked_up)) return Error::bad_value;
  m.reason = static_cast<RemoveReason>(reason);
  COOP_TRY(read_floats(r, m.position));
  if (r.left() != 0) {
    COOP_READ(r.u8(m.breaker));
    if (m.breaker == 0 || !valid_player_or_self(m.breaker)) return Error::bad_value;  // (0 is never written)
    if (m.reason == RemoveReason::hit) {
      m.reason = RemoveReason::dead;
      m.own_hit = true;
    }
  }
  return Error::none;
}

Error decode_body(Reader& r, Damage& m) {
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(read_object_id(r, m.id));
  COOP_READ(r.u16(m.epoch));
  std::uint32_t amount = 0;
  COOP_READ(r.u32(amount));
  m.amount = static_cast<std::int32_t>(amount);
  if (m.amount < 0) return Error::bad_value;
  COOP_READ(r.u8(m.cause));
  COOP_TRY(read_floats(r, m.position));
  // The tail tells by its length what follows: 12 the hit place, 152 the hit record (protocol 14), 164 both; protocol
  // 28: 16 more at the end for a rally_return's ball (16, 28, 168, 180; none of them one of the others).
  constexpr std::size_t kRecordBytes = kHitRecordWords * 4;
  constexpr std::size_t kRallyBytes = 16;
  const bool rally = m.cause == static_cast<std::uint8_t>(DamageCause::rally_return);
  std::size_t tail = r.left();
  if (rally) {
    if (tail < kRallyBytes) return Error::bad_value;
    tail -= kRallyBytes;
  }
  if (tail != 0 && tail != 12 && tail != kRecordBytes && tail != 12 + kRecordBytes && rally) return Error::bad_value;
  if (tail == 12 || tail == 12 + kRecordBytes) COOP_TRY(read_floats(r, m.hit_at.emplace()));
  if (tail == kRecordBytes || tail == 12 + kRecordBytes) {
    for (std::uint32_t& word : m.hit_record.emplace()) COOP_READ(r.u32(word));
  }
  if (rally) {
    RallyReturn& b = m.rally.emplace();
    std::uint32_t index = 0;
    COOP_READ(r.u32(b.key));
    COOP_READ(r.u32(index));
    b.index = static_cast<std::int32_t>(index);
    COOP_READ(r.u32(b.seq));
    COOP_READ(r.f32(b.link_distance));
    if (!std::isfinite(b.link_distance) || b.link_distance < 0.0f) return Error::bad_value;
  }
  return Error::none;
}

template <std::size_t N>
Error read_s16s(Reader& r, std::array<std::int16_t, N>& v) {
  for (std::int16_t& x : v) {
    std::uint16_t raw = 0;
    if (!r.u16(raw)) return Error::truncated;
    x = static_cast<std::int16_t>(raw);
  }
  return Error::none;
}

// u8 player, u32 seconds since midnight (below one day), u8 flags (bit 0
// jump, bit 1 held, bit 2 test_gate, the others 0).
Error encode_body(const TimeOfDay& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  if (m.seconds >= kSecondsPerDay || (m.flags & ~time_of_day::known) != 0) return Error::bad_value;
  w.u8(m.player_number);
  w.u32(m.seconds);
  w.u8(m.flags);
  return Error::none;
}

Error encode_body(const OcarinaNote& m, Writer& w) {
  if (!valid_player_or_self(m.player_number) || m.note > kOcarinaNotes) return Error::bad_value;
  w.u8(m.player_number);
  w.u8(m.note);
  return Error::none;
}

Error check_ocarina_sound(const OcarinaSound& m) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  if (m.what == ocarina_sound::stop_all) return m.id == 0 ? Error::none : Error::bad_value;
  if (m.what != ocarina_sound::start && m.what != ocarina_sound::stop) return Error::bad_value;
  return m.id >= kOcarinaSoundFirst && m.id <= kOcarinaSoundLast ? Error::none : Error::bad_value;
}

Error encode_body(const OcarinaSound& m, Writer& w) {
  COOP_TRY(check_ocarina_sound(m));
  w.u8(m.player_number);
  w.u8(m.id);
  w.u8(m.what);
  w.u8(m.seq);
  return Error::none;
}

Error decode_body(Reader& r, OcarinaSound& m) {
  m = OcarinaSound{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.id));
  COOP_READ(r.u8(m.what));
  COOP_READ(r.u8(m.seq));
  return check_ocarina_sound(m);
}

Error check_ocarina_bend(const OcarinaBend& m) {
  if (!valid_player_or_self(m.player_number) || m.vibrato > kOcarinaVibratoMost) return Error::bad_value;
  return Error::none;
}

Error encode_body(const OcarinaBend& m, Writer& w) {
  COOP_TRY(check_ocarina_bend(m));
  w.u8(m.player_number);
  w.u8(static_cast<std::uint8_t>(m.pitch));
  w.u8(m.vibrato);
  return Error::none;
}

Error decode_body(Reader& r, OcarinaBend& m) {
  m = OcarinaBend{};
  std::uint8_t pitch = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(pitch));
  COOP_READ(r.u8(m.vibrato));
  m.pitch = static_cast<std::int8_t>(pitch);
  return check_ocarina_bend(m);
}

Error check_flag_digest(const FlagDigest& m) {
  return valid_player_or_self(m.player_number) ? Error::none : Error::bad_value;
}

Error encode_body(const FlagDigest& m, Writer& w) {
  COOP_TRY(check_flag_digest(m));
  w.u8(m.player_number);
  w.u32(m.list_id);
  w.u16(m.count);
  w.u64(m.held);
  for (const std::uint32_t b : m.buckets) w.u32(b);
  return Error::none;
}

Error decode_body(Reader& r, FlagDigest& m) {
  m = FlagDigest{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u32(m.list_id));
  COOP_READ(r.u16(m.count));
  COOP_READ(r.u64(m.held));
  for (std::uint32_t& b : m.buckets) COOP_READ(r.u32(b));
  return check_flag_digest(m);
}

Error check_flag_digest_ask(const FlagDigestAsk& m) {
  if (!valid_player_or_self(m.player_number) || m.buckets.empty() || m.buckets.size() > kFlagDigestBuckets) {
    return Error::bad_value;
  }
  std::uint64_t seen = 0;
  for (const std::uint8_t b : m.buckets) {
    if (b >= kFlagDigestBuckets || (seen & (std::uint64_t{1} << b)) != 0) return Error::bad_value;
    seen |= std::uint64_t{1} << b;
  }
  return Error::none;
}

Error encode_body(const FlagDigestAsk& m, Writer& w) {
  COOP_TRY(check_flag_digest_ask(m));
  w.u8(m.player_number);
  w.u32(m.list_id);
  w.u8(static_cast<std::uint8_t>(m.buckets.size()));
  for (const std::uint8_t b : m.buckets) w.u8(b);
  return Error::none;
}

Error decode_body(Reader& r, FlagDigestAsk& m) {
  m = FlagDigestAsk{};
  std::uint8_t n = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u32(m.list_id));
  COOP_READ(r.u8(n));
  if (n == 0 || n > kFlagDigestBuckets) return Error::bad_value;
  m.buckets.resize(n);
  for (std::uint8_t& b : m.buckets) COOP_READ(r.u8(b));
  return check_flag_digest_ask(m);
}

Error check_voice_frame(const VoiceFrame& m) {
  if (!valid_player_or_self(m.player_number) || (m.flags & ~voice::end) != 0) return Error::bad_value;
  const bool end = (m.flags & voice::end) != 0;
  if (end ? !m.opus.empty() : (m.opus.empty() || m.opus.size() > kMaxVoiceBytes)) {
    return Error::bad_value;
  }
  return Error::none;
}

Error encode_body(const VoiceFrame& m, Writer& w) {
  COOP_TRY(check_voice_frame(m));
  w.u8(m.player_number);
  w.u16(m.sequence);
  w.u8(m.flags);
  w.bytes(m.opus.data(), m.opus.size());
  return Error::none;
}

Error decode_body(Reader& r, VoiceFrame& m) {
  m = VoiceFrame{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u16(m.sequence));
  COOP_READ(r.u8(m.flags));
  std::span<const std::uint8_t> rest;
  r.take(r.left(), rest);
  m.opus.assign(rest.begin(), rest.end());
  return check_voice_frame(m);
}

Error decode_body(Reader& r, OcarinaNote& m) {
  m = OcarinaNote{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.note));
  if (!valid_player_or_self(m.player_number) || m.note > kOcarinaNotes) return Error::bad_value;
  return Error::none;
}

Error check_player_look(const PlayerLook& m) {
  if (!valid_player_or_self(m.player_number) || m.parts.size() > kMaxLookParts) return Error::bad_value;
  std::uint64_t seen = 0;
  for (const LookPart& p : m.parts) {
    if (p.part >= kMaxLookParts || p.colour > 0xFFFFFFu || (seen >> p.part) & 1u) return Error::bad_value;
    seen |= std::uint64_t{1} << p.part;
  }
  return Error::none;
}

Error encode_body(const PlayerLook& m, Writer& w) {
  COOP_TRY(check_player_look(m));
  w.u8(m.player_number);
  w.u8(static_cast<std::uint8_t>(m.parts.size()));
  for (const LookPart& p : m.parts) {
    w.u8(p.part);
    w.u8(static_cast<std::uint8_t>(p.colour >> 16));
    w.u8(static_cast<std::uint8_t>(p.colour >> 8));
    w.u8(static_cast<std::uint8_t>(p.colour));
  }
  return Error::none;
}

Error decode_body(Reader& r, PlayerLook& m) {
  m = PlayerLook{};
  std::uint8_t n = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(n));
  if (n > kMaxLookParts) return Error::bad_value;
  for (std::uint8_t i = 0; i < n; ++i) {
    LookPart p;
    std::uint8_t rgb[3] = {};
    COOP_READ(r.u8(p.part));
    COOP_READ(r.u8(rgb[0]));
    COOP_READ(r.u8(rgb[1]));
    COOP_READ(r.u8(rgb[2]));
    p.colour = (std::uint32_t{rgb[0]} << 16) | (std::uint32_t{rgb[1]} << 8) | rgb[2];
    m.parts.push_back(p);
  }
  return check_player_look(m);
}

Error check_link_sound(const LinkSound& m) {
  if (!valid_player_or_self(m.player_number) || !valid_link_sound_name(m.name) ||
      (m.piece != 0 && m.piece != kLinkEffectNavi)) {
    return Error::bad_value;
  }
  return Error::none;
}

Error encode_body(const LinkSound& m, Writer& w) {
  COOP_TRY(check_link_sound(m));
  w.u8(m.player_number);
  w.str(m.name);
  w.u8(m.piece);  // build-sync-net-lanes-0144 (protocol 27): 0 the Link, kLinkEffectNavi her Navi's voice
  return Error::none;
}

Error decode_body(Reader& r, LinkSound& m) {
  m = LinkSound{};
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(r.str(m.name, kMaxLinkSoundChars));
  COOP_READ(r.u8(m.piece));
  return check_link_sound(m);
}

Error encode_body(const EnemySound& m, Writer& w) {
  COOP_TRY(check_object_id(m.id));
  if (!valid_player_or_self(m.player_number) || !valid_link_sound_name(m.name)) return Error::bad_value;
  w.u8(m.player_number);
  write_object_id(m.id, w);
  w.str(m.name);
  return Error::none;
}

Error decode_body(Reader& r, EnemySound& m) {
  m = EnemySound{};
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(read_object_id(r, m.id));
  COOP_TRY(r.str(m.name, kMaxLinkSoundChars));
  if (!valid_player_or_self(m.player_number) || !valid_link_sound_name(m.name)) return Error::bad_value;
  return Error::none;
}

// ROGUE_WAVE: u8 player, u8 element (not 0), u8 serial, start and end 3 x f32 each (finite, within kMaxWavePlace).
Error check_rogue_wave(const RogueWave& m) {
  const auto ok = [](float v) { return std::isfinite(v) && std::abs(v) <= kMaxWavePlace; };
  if (!valid_player_or_self(m.player_number) || m.element == 0 || !std::all_of(m.start.begin(), m.start.end(), ok) ||
      !std::all_of(m.end.begin(), m.end.end(), ok)) {
    return Error::bad_value;
  }
  return Error::none;
}

Error encode_body(const RogueWave& m, Writer& w) {
  COOP_TRY(check_rogue_wave(m));
  w.u8(m.player_number);
  w.u8(m.element);
  w.u8(m.serial);
  for (const float v : m.start) w.f32(v);
  for (const float v : m.end) w.f32(v);
  return Error::none;
}

Error decode_body(Reader& r, RogueWave& m) {
  m = RogueWave{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.element));
  COOP_READ(r.u8(m.serial));
  for (float& v : m.start) COOP_READ(r.f32(v));
  for (float& v : m.end) COOP_READ(r.f32(v));
  return check_rogue_wave(m);
}

Error check_link_effect(const LinkEffect& m) {
  if (!valid_player_or_self(m.player_number) || (m.flags & ~kLinkEffectFlags) != 0 ||
      !valid_link_sound_name(m.name) || m.piece > kLinkEffectNavi) {
    return Error::bad_value;
  }
  return Error::none;
}

Error encode_body(const LinkEffect& m, Writer& w) {
  COOP_TRY(check_link_effect(m));
  w.u8(m.player_number);
  w.u8(m.flags);
  w.u8(m.piece);
  w.str(m.name);
  return Error::none;
}

Error decode_body(Reader& r, LinkEffect& m) {
  m = LinkEffect{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.flags));
  COOP_READ(r.u8(m.piece));
  COOP_TRY(r.str(m.name, kMaxLinkSoundChars));
  return check_link_effect(m);
}

Error decode_body(Reader& r, TimeOfDay& m) {
  m = TimeOfDay{};
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_READ(r.u32(m.seconds));
  COOP_READ(r.u8(m.flags));
  if (m.seconds >= kSecondsPerDay || (m.flags & ~time_of_day::known) != 0) return Error::bad_value;
  return Error::none;
}

// u8 player, str scene (1 to 64 chars), 3 x f32 position (finite), f32
// radius (above 0, at most 100), u8 flags, 9 x f32 sweep (finite or NaN).
bool finite_or_nan(float f) { return std::isfinite(f) || std::isnan(f); }
bool same_float(float a, float b) {
  return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b) ||
         (std::isnan(a) && std::isnan(b)) || a == b;
}
Error check_grass_cut(const GrassCut& m) {
  if (m.scene.empty()) return Error::bad_value;
  COOP_TRY(check_string(m.scene, kMaxSceneChars));
  if (!all_finite(m.position) || !std::isfinite(m.radius) || m.radius <= 0.0f ||
      m.radius > kMaxGrassCutRadius) {
    return Error::bad_value;
  }
  for (const Vec3& v : m.sweep) {
    for (float f : v) {
      if (!finite_or_nan(f)) return Error::bad_value;
    }
  }
  return Error::none;
}

Error encode_body(const GrassCut& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_grass_cut(m));
  w.u8(m.player_number);
  w.str(m.scene);
  for (float f : m.position) w.f32(f);
  w.f32(m.radius);
  w.u8(m.flags);
  for (const Vec3& v : m.sweep) {
    for (float f : v) w.f32(f);
  }
  return Error::none;
}

Error decode_body(Reader& r, GrassCut& m) {
  m = GrassCut{};
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  for (float& f : m.position) COOP_READ(r.f32(f));
  COOP_READ(r.f32(m.radius));
  COOP_READ(r.u8(m.flags));
  for (Vec3& v : m.sweep) {
    for (float& f : v) COOP_READ(r.f32(f));
  }
  return check_grass_cut(m);
}

// The shared head of the WORLD_* messages: u8 player, str scene (1 to 64
// chars), u64 placement hash (not 0, not ~0).
Error check_world(std::uint8_t player, const std::string& scene, std::uint64_t hash) {
  if (!valid_player_or_self(player) || scene.empty() || hash == 0 ||
      hash == ~std::uint64_t{0}) {
    return Error::bad_value;
  }
  return check_string(scene, kMaxSceneChars);
}

bool unit_quat(const Quat& q) {
  if (!all_finite(q)) return false;
  const float n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
  return n > 0.98f && n < 1.02f;
}

// head, 3 x f32 position (finite), u8 flags.
Error encode_body(const WorldBreak& m, Writer& w) {
  COOP_TRY(check_world(m.player_number, m.scene, m.hash));
  if (!all_finite(m.position) || (m.flags & ~(world_break::restored | world_break::kept)) != 0 ||
      (m.flags & world_break::restored && m.flags & world_break::kept)) return Error::bad_value;
  w.u8(m.player_number);
  w.str(m.scene);
  w.u64(m.hash);
  for (float f : m.position) w.f32(f);
  w.u8(m.flags);
  return Error::none;
}

Error decode_body(Reader& r, WorldBreak& m) {
  m = WorldBreak{};
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  COOP_READ(r.u64(m.hash));
  for (float& f : m.position) COOP_READ(r.f32(f));
  COOP_READ(r.u8(m.flags));
  COOP_TRY(check_world(m.player_number, m.scene, m.hash));
  if (!all_finite(m.position) || (m.flags & ~(world_break::restored | world_break::kept)) != 0 ||
      (m.flags & world_break::restored && m.flags & world_break::kept)) return Error::bad_value;
  return Error::none;
}

// head, u64 server time, 3 x f32 position (finite), 4 x f32 rotation (unit
// quaternion x y z w), u8 flags.
Error encode_body(const WorldMove& m, Writer& w) {
  COOP_TRY(check_world(m.player_number, m.scene, m.hash));
  if (!all_finite(m.position) || !unit_quat(m.rotation) || (m.flags & ~world_move::carried) != 0) {
    return Error::bad_value;
  }
  w.u8(m.player_number);
  w.str(m.scene);
  w.u64(m.hash);
  w.u64(m.time_us);
  for (float f : m.position) w.f32(f);
  for (float f : m.rotation) w.f32(f);
  w.u8(m.flags);
  return Error::none;
}

Error decode_body(Reader& r, WorldMove& m) {
  m = WorldMove{};
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  COOP_READ(r.u64(m.hash));
  COOP_READ(r.u64(m.time_us));
  for (float& f : m.position) COOP_READ(r.f32(f));
  for (float& f : m.rotation) COOP_READ(r.f32(f));
  COOP_READ(r.u8(m.flags));
  COOP_TRY(check_world(m.player_number, m.scene, m.hash));
  if (!all_finite(m.position) || !unit_quat(m.rotation) || (m.flags & ~world_move::carried) != 0) {
    return Error::bad_value;
  }
  return Error::none;
}

// head, 3 x f32 position (finite), 4 x f32 rotation (unit quaternion).
Error encode_body(const WorldPlace& m, Writer& w) {
  COOP_TRY(check_world(m.player_number, m.scene, m.hash));
  if (!all_finite(m.position) || !unit_quat(m.rotation)) return Error::bad_value;
  w.u8(m.player_number);
  w.str(m.scene);
  w.u64(m.hash);
  for (float f : m.position) w.f32(f);
  for (float f : m.rotation) w.f32(f);
  return Error::none;
}

Error decode_body(Reader& r, WorldPlace& m) {
  m = WorldPlace{};
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  COOP_READ(r.u64(m.hash));
  for (float& f : m.position) COOP_READ(r.f32(f));
  for (float& f : m.rotation) COOP_READ(r.f32(f));
  COOP_TRY(check_world(m.player_number, m.scene, m.hash));
  if (!all_finite(m.position) || !unit_quat(m.rotation)) return Error::bad_value;
  return Error::none;
}

// head, 3 x f32 at (finite), 3 x f32 from (finite).
Error encode_body(const WorldHit& m, Writer& w) {
  COOP_TRY(check_world(m.player_number, m.scene, m.hash));
  if (!all_finite(m.at) || !all_finite(m.from)) return Error::bad_value;
  w.u8(m.player_number);
  w.str(m.scene);
  w.u64(m.hash);
  for (float f : m.at) w.f32(f);
  for (float f : m.from) w.f32(f);
  return Error::none;
}

Error decode_body(Reader& r, WorldHit& m) {
  m = WorldHit{};
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  COOP_READ(r.u64(m.hash));
  for (float& f : m.at) COOP_READ(r.f32(f));
  for (float& f : m.from) COOP_READ(r.f32(f));
  COOP_TRY(check_world(m.player_number, m.scene, m.hash));
  if (!all_finite(m.at) || !all_finite(m.from)) return Error::bad_value;
  return Error::none;
}

// DUNGEON_EVENT: u8 player, scene, name.
Error check_dungeon_event(const DungeonEvent& m) {
  if (!valid_player_or_self(m.player_number) || m.scene.empty() || m.name.empty()) {
    return Error::bad_value;
  }
  COOP_TRY(check_string(m.scene, kMaxSceneChars));
  return check_string(m.name, kMaxEventNameChars);
}

Error encode_body(const DungeonEvent& m, Writer& w) {
  COOP_TRY(check_dungeon_event(m));
  w.u8(m.player_number);
  w.str(m.scene);
  w.str(m.name);
  return Error::none;
}

Error decode_body(Reader& r, DungeonEvent& m) {
  m = DungeonEvent{};
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  COOP_TRY(r.str(m.name, kMaxEventNameChars));
  return check_dungeon_event(m);
}

// DOOR_PLAY: u8 player, u64 placement, u32 command.
Error check_door_play(const DoorPlay& m) {
  if (!valid_player_or_self(m.player_number) || m.placement == 0 || m.placement == ~std::uint64_t{0} ||
      m.command == 0) {
    return Error::bad_value;
  }
  return Error::none;
}

// STORY_END: u8 player, u32 name hash, u8 bits.
Error check_story_end(const StoryEnd& m) {
  if (!valid_player_or_self(m.player_number) || m.name == 0 || (m.bits & ~story_end::skipped) != 0) {
    return Error::bad_value;
  }
  return Error::none;
}

Error encode_body(const DoorPlay& m, Writer& w) {
  COOP_TRY(check_door_play(m));
  w.u8(m.player_number);
  w.u64(m.placement);
  w.u32(m.command);
  return Error::none;
}

Error decode_body(Reader& r, DoorPlay& m) {
  m = DoorPlay{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u64(m.placement));
  COOP_READ(r.u32(m.command));
  return check_door_play(m);
}

// PICKUP_SHARE: u8 player, u32 epoch (not 0), u32 seq, u8 kind (below kPickupShareKinds), u16 amount (1 to 1000).
Error check_pickup_share(const PickupShare& m) {
  if (!valid_player_or_self(m.player_number) || m.epoch == 0 || m.kind >= kPickupShareKinds || m.amount == 0 ||
      m.amount > kMaxPickupShareAmount) {
    return Error::bad_value;
  }
  return Error::none;
}

Error encode_body(const PickupShare& m, Writer& w) {
  COOP_TRY(check_pickup_share(m));
  w.u8(m.player_number);
  w.u32(m.epoch);
  w.u32(m.seq);
  w.u8(m.kind);
  w.u16(m.amount);
  return Error::none;
}

Error decode_body(Reader& r, PickupShare& m) {
  m = PickupShare{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u32(m.epoch));
  COOP_READ(r.u32(m.seq));
  COOP_READ(r.u8(m.kind));
  COOP_READ(r.u16(m.amount));
  return check_pickup_share(m);
}

Error encode_body(const StoryEnd& m, Writer& w) {
  COOP_TRY(check_story_end(m));
  w.u8(m.player_number);
  w.u32(m.name);
  w.u8(m.bits);
  return Error::none;
}

Error decode_body(Reader& r, StoryEnd& m) {
  m = StoryEnd{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u32(m.name));
  COOP_READ(r.u8(m.bits));
  return check_story_end(m);
}

// STORY_RUNS: u8 player, scene, name, 3 x f32 place, u8 bits.
Error check_story_runs(const StoryRuns& m) {
  if (!valid_player_or_self(m.player_number) || m.scene.empty() || m.name.empty() || !all_finite(m.place) ||
      (m.bits & ~story_runs::running) != 0) {
    return Error::bad_value;
  }
  COOP_TRY(check_string(m.scene, kMaxSceneChars));
  return check_string(m.name, kMaxEventNameChars);
}

Error encode_body(const StoryRuns& m, Writer& w) {
  COOP_TRY(check_story_runs(m));
  w.u8(m.player_number);
  w.str(m.scene);
  w.str(m.name);
  for (const float f : m.place) w.f32(f);
  w.u8(m.bits);
  return Error::none;
}

Error decode_body(Reader& r, StoryRuns& m) {
  m = StoryRuns{};
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  COOP_TRY(r.str(m.name, kMaxEventNameChars));
  for (float& f : m.place) COOP_READ(r.f32(f));
  COOP_READ(r.u8(m.bits));
  return check_story_runs(m);
}

// SWITCH_STATE: u8 player, scene, name, 3 x f32 place, u32 plug, u8 on.
Error check_switch_state(const SwitchState& m) {
  if (!valid_player_or_self(m.player_number) || m.scene.empty() || m.name.empty() || m.plug == 0 ||
      !all_finite(m.place)) {
    return Error::bad_value;
  }
  COOP_TRY(check_string(m.scene, kMaxSceneChars));
  return check_string(m.name, kMaxSwitchNameChars);
}

Error encode_body(const SwitchState& m, Writer& w) {
  COOP_TRY(check_switch_state(m));
  w.u8(m.player_number);
  w.str(m.scene);
  w.str(m.name);
  for (const float f : m.place) w.f32(f);
  w.u32(m.plug);
  w.u8(m.on ? 1 : 0);
  return Error::none;
}

Error decode_body(Reader& r, SwitchState& m) {
  m = SwitchState{};
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  COOP_TRY(r.str(m.name, kMaxSwitchNameChars));
  for (float& f : m.place) COOP_READ(r.f32(f));
  COOP_READ(r.u32(m.plug));
  std::uint8_t on = 0;
  COOP_READ(r.u8(on));
  if (on > 1) return Error::bad_value;
  m.on = on == 1;
  return check_switch_state(m);
}

// PLATFORM_CLOCK: u8 player, scene, u64 server time, u8 count, then count x
// (u64 hash, u64 key, f32 value, f32 rate, f32 cycle).
Error check_platform_tick(const PlatformTick& t) {
  if (t.hash == 0 || t.hash == ~std::uint64_t{0}) return Error::bad_value;
  const std::uint64_t region = t.key >> 32;
  const std::uint64_t offset = t.key & 0xffffffffu;
  if (offset % 4 != 0) return Error::bad_value;
  if (region == kPlatformAsFrameRegion) {
    if (offset != 0) return Error::bad_value;
  } else if (region == kPlatformWaveNodeRegion || region == kPlatformRotateNodeRegion) {
    if (offset < kPlatformNodeFrom || offset >= kPlatformNodeTo) return Error::bad_value;
  } else if (region == 0) {
    if (offset >= kPlatformActorBytes) return Error::bad_value;
  } else if (region < 2 || region - 2 >= kPlatformComponents || offset >= kPlatformComponentBytes) {
    return Error::bad_value;
  }
  if (!std::isfinite(t.value) || !std::isfinite(t.rate) || !std::isfinite(t.cycle) ||
      std::fabs(t.value) > kMaxPlatformValue || t.rate == 0.0f ||
      std::fabs(t.rate) > kMaxPlatformRate || t.cycle < 0.0f || t.cycle > kMaxPlatformValue) {
    return Error::bad_value;
  }
  return Error::none;
}

Error check_platform_clock(const PlatformClock& m) {
  if (!valid_player_or_self(m.player_number) || m.scene.empty() || m.server_time_us == 0 ||
      m.ticks.empty() || m.ticks.size() > kMaxPlatformTicks) {
    return Error::bad_value;
  }
  COOP_TRY(check_string(m.scene, kMaxSceneChars));
  for (std::size_t i = 0; i < m.ticks.size(); ++i) {
    COOP_TRY(check_platform_tick(m.ticks[i]));
    for (std::size_t j = 0; j < i; ++j) {
      if (m.ticks[j].hash == m.ticks[i].hash) return Error::bad_value;
    }
  }
  return Error::none;
}

Error encode_body(const PlatformClock& m, Writer& w) {
  COOP_TRY(check_platform_clock(m));
  w.u8(m.player_number);
  w.str(m.scene);
  w.u64(m.server_time_us);
  w.u8(static_cast<std::uint8_t>(m.ticks.size()));
  for (const PlatformTick& t : m.ticks) {
    w.u64(t.hash);
    w.u64(t.key);
    w.f32(t.value);
    w.f32(t.rate);
    w.f32(t.cycle);
  }
  return Error::none;
}

Error decode_body(Reader& r, PlatformClock& m) {
  m = PlatformClock{};
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  COOP_READ(r.u64(m.server_time_us));
  std::uint8_t count = 0;
  COOP_READ(r.u8(count));
  if (count == 0 || count > kMaxPlatformTicks) return Error::bad_value;
  m.ticks.resize(count);
  for (PlatformTick& t : m.ticks) {
    COOP_READ(r.u64(t.hash));
    COOP_READ(r.u64(t.key));
    COOP_READ(r.f32(t.value));
    COOP_READ(r.f32(t.rate));
    COOP_READ(r.f32(t.cycle));
  }
  return check_platform_clock(m);
}

// PLATFORM_COUNTER: u8 player, scene, u64 server time, u8 count, then count
// x (u64 key, u32 period, u32 since, u32 starts).
Error check_platform_counter(const PlatformCounter& m) {
  if (!valid_player_or_self(m.player_number) || m.scene.empty() || m.server_time_us == 0 ||
      m.ticks.empty() || m.ticks.size() > kMaxPlatformCounters) {
    return Error::bad_value;
  }
  COOP_TRY(check_string(m.scene, kMaxSceneChars));
  for (std::size_t i = 0; i < m.ticks.size(); ++i) {
    const CounterTick& t = m.ticks[i];
    if (t.key == 0 || t.period_us < kMinCounterPeriodUs || t.starts == 0) return Error::bad_value;
    for (std::size_t j = 0; j < i; ++j) {
      if (m.ticks[j].key == t.key) return Error::bad_value;
    }
  }
  return Error::none;
}

Error encode_body(const PlatformCounter& m, Writer& w) {
  COOP_TRY(check_platform_counter(m));
  w.u8(m.player_number);
  w.str(m.scene);
  w.u64(m.server_time_us);
  w.u8(static_cast<std::uint8_t>(m.ticks.size()));
  for (const CounterTick& t : m.ticks) {
    w.u64(t.key);
    w.u32(t.period_us);
    w.u32(t.since_us);
    w.u32(t.starts);
  }
  return Error::none;
}

Error decode_body(Reader& r, PlatformCounter& m) {
  m = PlatformCounter{};
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  COOP_READ(r.u64(m.server_time_us));
  std::uint8_t count = 0;
  COOP_READ(r.u8(count));
  if (count == 0 || count > kMaxPlatformCounters) return Error::bad_value;
  m.ticks.resize(count);
  for (CounterTick& t : m.ticks) {
    COOP_READ(r.u64(t.key));
    COOP_READ(r.u32(t.period_us));
    COOP_READ(r.u32(t.since_us));
    COOP_READ(r.u32(t.starts));
  }
  return check_platform_counter(m);
}

// ---------------------------------------------------------------- mods

// A mod id: [a-z0-9][a-z0-9._-]*, 1 to kMaxModIdChars. A setting key: [a-z0-9_], 1 to kMaxModSettingKeyChars.
bool valid_mod_id(std::string_view id) {
  if (id.empty() || id.size() > kMaxModIdChars) return false;
  for (std::size_t i = 0; i < id.size(); ++i) {
    const char c = id[i];
    const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    if (!alnum && (i == 0 || (c != '.' && c != '_' && c != '-'))) return false;
  }
  return true;
}
bool valid_mod_key(std::string_view key) {
  if (key.empty() || key.size() > kMaxModSettingKeyChars) return false;
  for (const char c : key) {
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
  }
  return true;
}

Error check_mod_list(const ModList& m) {
  if (!valid_player_or_self(m.player_number) || m.mods.size() > kMaxModEntries) return Error::bad_value;
  for (std::size_t i = 0; i < m.mods.size(); ++i) {
    if (!valid_mod_id(m.mods[i].id)) return Error::bad_value;
    COOP_TRY(check_string(m.mods[i].version, kMaxModVersionChars));
    for (std::size_t j = 0; j < i; ++j) {
      if (m.mods[j].id == m.mods[i].id) return Error::bad_value;
    }
  }
  return Error::none;
}

// MOD_LIST: u8 player, u8 count, then per mod: str id, str version, 16 bytes hash.
Error encode_body(const ModList& m, Writer& w) {
  COOP_TRY(check_mod_list(m));
  w.u8(m.player_number);
  w.u8(static_cast<std::uint8_t>(m.mods.size()));
  for (const ModEntry& e : m.mods) {
    w.str(e.id);
    w.str(e.version);
    w.bytes(e.hash.data(), e.hash.size());
  }
  return Error::none;
}

Error decode_body(Reader& r, ModList& m) {
  m = ModList{};
  std::uint8_t count = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(count));
  if (count > kMaxModEntries) return Error::bad_value;
  m.mods.resize(count);
  for (ModEntry& e : m.mods) {
    COOP_TRY(r.str(e.id, kMaxModIdChars));
    COOP_TRY(r.str(e.version, kMaxModVersionChars));
    std::span<const std::uint8_t> hash;
    COOP_READ(r.take(e.hash.size(), hash));
    std::copy(hash.begin(), hash.end(), e.hash.begin());
  }
  return check_mod_list(m);
}

Error check_mod_settings(const ModSettings& m) {
  if (!valid_player_or_self(m.player_number) || m.settings.size() > kMaxModSettingEntries) return Error::bad_value;
  return check_mod_setting_values(m.settings);
}

// Split screen (docs/protocol.md, "Local players").
bool valid_seat(std::uint8_t seat) { return seat >= 1 && seat <= kMaxLocalSeats; }

// LOCAL_JOIN: u8 seat (1 to 3), str nickname (1 to 16).
Error encode_body(const LocalJoin& m, Writer& w) {
  if (!valid_seat(m.seat) || m.nickname.empty()) return Error::bad_value;
  COOP_TRY(check_string(m.nickname, kMaxNicknameChars));
  w.u8(m.seat);
  w.str(m.nickname);
  return Error::none;
}

Error decode_body(Reader& r, LocalJoin& m) {
  m = LocalJoin{};
  COOP_READ(r.u8(m.seat));
  COOP_TRY(r.str(m.nickname, kMaxNicknameChars));
  if (!valid_seat(m.seat) || m.nickname.empty()) return Error::bad_value;
  return Error::none;
}

// LOCAL_JOINED: u8 seat, u8 player (0: refused), u8 reason (0 when joined).
Error encode_body(const LocalJoined& m, Writer& w) {
  if (!valid_seat(m.seat) || (m.player_number != 0 && !valid_player(m.player_number))) return Error::bad_value;
  w.u8(m.seat);
  w.u8(m.player_number);
  w.u8(m.player_number != 0 ? 0 : static_cast<std::uint8_t>(m.reason));
  return Error::none;
}

Error decode_body(Reader& r, LocalJoined& m) {
  m = LocalJoined{};
  std::uint8_t reason = 0;
  COOP_READ(r.u8(m.seat));
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(reason));
  if (!valid_seat(m.seat) || (m.player_number != 0 && !valid_player(m.player_number))) return Error::bad_value;
  if (m.player_number == 0) {
    if (reason == 0) return Error::bad_value;
    m.reason = static_cast<RefuseReason>(reason);
  } else if (reason != 0) {
    return Error::bad_value;
  }
  return Error::none;
}

// MOD_SETTINGS: u8 player, u8 count, then per setting: str mod id, str key, str value.
Error encode_body(const ModSettings& m, Writer& w) {
  COOP_TRY(check_mod_settings(m));
  w.u8(m.player_number);
  w.u8(static_cast<std::uint8_t>(m.settings.size()));
  for (const ModSetting& s : m.settings) {
    w.str(s.mod_id);
    w.str(s.key);
    w.str(s.value);
  }
  return Error::none;
}

Error decode_body(Reader& r, ModSettings& m) {
  m = ModSettings{};
  std::uint8_t count = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(count));
  if (count > kMaxModSettingEntries) return Error::bad_value;
  m.settings.resize(count);
  for (ModSetting& s : m.settings) {
    COOP_TRY(r.str(s.mod_id, kMaxModIdChars));
    COOP_TRY(r.str(s.key, kMaxModSettingKeyChars));
    COOP_TRY(r.str(s.value, kMaxModSettingValueChars));
  }
  return check_mod_settings(m);
}

Error check_mod_data(const ModData& m) {
  if (!valid_player_or_self(m.player_number) || !valid_mod_id(m.mod_id) || !valid_mod_key(m.key) ||
      m.value.size() > kMaxModDataBytes) {
    return Error::bad_value;
  }
  return Error::none;
}

// MOD_DATA: u8 player, str mod id, str key, u8 length (0 to 64), then the value's bytes.
Error encode_body(const ModData& m, Writer& w) {
  COOP_TRY(check_mod_data(m));
  w.u8(m.player_number);
  w.str(m.mod_id);
  w.str(m.key);
  w.u8(static_cast<std::uint8_t>(m.value.size()));
  w.bytes(m.value.data(), m.value.size());
  return Error::none;
}

Error decode_body(Reader& r, ModData& m) {
  m = ModData{};
  std::uint8_t size = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(r.str(m.mod_id, kMaxModIdChars));
  COOP_TRY(r.str(m.key, kMaxModSettingKeyChars));
  COOP_READ(r.u8(size));
  if (size > kMaxModDataBytes) return Error::bad_value;
  std::span<const std::uint8_t> bytes;
  COOP_READ(r.take(size, bytes));
  m.value.assign(bytes.begin(), bytes.end());
  return check_mod_data(m);
}

// LOCAL_LEAVE: u8 seat.
Error encode_body(const LocalLeave& m, Writer& w) {
  if (!valid_seat(m.seat)) return Error::bad_value;
  w.u8(m.seat);
  return Error::none;
}

Error decode_body(Reader& r, LocalLeave& m) {
  m = LocalLeave{};
  COOP_READ(r.u8(m.seat));
  return valid_seat(m.seat) ? Error::none : Error::bad_value;
}

// LOCAL_SAMPLE, LOCAL_MESSAGE: u8 seat, then the inner message as encode()
// makes it (header included) to the end of the body. It must decode, be of a
// type this envelope carries, and hold no other envelope.
Error check_inner(std::span<const std::uint8_t> inner, bool (*carries)(MessageType)) {
  Message m;
  COOP_TRY(decode(inner, m));
  return carries(type_of(m)) ? Error::none : Error::bad_value;
}

template <typename Envelope>
Error encode_envelope(const Envelope& m, Writer& w, bool (*carries)(MessageType)) {
  if (!valid_seat(m.seat)) return Error::bad_value;
  COOP_TRY(check_inner(m.inner, carries));
  w.u8(m.seat);
  w.bytes(m.inner.data(), m.inner.size());
  return Error::none;
}

template <typename Envelope>
Error decode_envelope(Reader& r, Envelope& m, bool (*carries)(MessageType)) {
  m = Envelope{};
  COOP_READ(r.u8(m.seat));
  if (!valid_seat(m.seat)) return Error::bad_value;
  std::span<const std::uint8_t> inner;
  COOP_READ(r.take(r.left(), inner));
  COOP_TRY(check_inner(inner, carries));
  m.inner.assign(inner.begin(), inner.end());
  return Error::none;
}

Error encode_body(const LocalSample& m, Writer& w) { return encode_envelope(m, w, local_sample_carries); }
Error decode_body(Reader& r, LocalSample& m) { return decode_envelope(r, m, local_sample_carries); }
Error encode_body(const LocalMessage& m, Writer& w) { return encode_envelope(m, w, local_message_carries); }
Error decode_body(Reader& r, LocalMessage& m) { return decode_envelope(r, m, local_message_carries); }

// BOSS_SCENE: u8 player, scene, u8 boss (0 to 15), u8 kind (1 to 4), 3 x f32 position, u16 start_in_ms (protocol 28:
// written only when not 0, so a scene with no shared start is the same body a protocol 28 reader of 0.15.1 reads;
// a body without it reads as 0).
Error check_boss_scene(const BossScene& m) {
  if (!valid_player_or_self(m.player_number) || m.scene.empty() || m.boss > kMaxSceneBoss) {
    return Error::bad_value;
  }
  const auto kind = static_cast<std::uint8_t>(m.kind);
  if (kind < static_cast<std::uint8_t>(BossSceneKind::intro_start) ||
      kind > static_cast<std::uint8_t>(BossSceneKind::outro_end) || !all_finite(m.position)) {
    return Error::bad_value;
  }
  return check_string(m.scene, kMaxSceneChars);
}

Error encode_body(const BossScene& m, Writer& w) {
  COOP_TRY(check_boss_scene(m));
  w.u8(m.player_number);
  w.str(m.scene);
  w.u8(m.boss);
  w.u8(static_cast<std::uint8_t>(m.kind));
  for (float f : m.position) w.f32(f);
  if (m.start_in_ms != 0) w.u16(m.start_in_ms);
  return Error::none;
}

Error decode_body(Reader& r, BossScene& m) {
  m = BossScene{};
  std::uint8_t kind = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  COOP_READ(r.u8(m.boss));
  COOP_READ(r.u8(kind));
  for (float& f : m.position) COOP_READ(r.f32(f));
  if (r.left() != 0) COOP_READ(r.u16(m.start_in_ms));
  m.kind = static_cast<BossSceneKind>(kind);
  return check_boss_scene(m);
}

// BOSS_ALIVE: u8 player, u16 known, u16 alive (both within kBossAliveMask, alive within known).
Error check_boss_alive(const BossAlive& m) {
  if (!valid_player_or_self(m.player_number) || (m.known & ~kBossAliveMask) != 0 || (m.alive & ~m.known) != 0) {
    return Error::bad_value;
  }
  return Error::none;
}

Error encode_body(const BossAlive& m, Writer& w) {
  COOP_TRY(check_boss_alive(m));
  w.u8(m.player_number);
  w.u16(m.known);
  w.u16(m.alive);
  return Error::none;
}

Error decode_body(Reader& r, BossAlive& m) {
  m = BossAlive{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u16(m.known));
  COOP_READ(r.u16(m.alive));
  return check_boss_alive(m);
}

// EMOTE: u8 player, u8 id (1 to kMaxEmoteId).
Error check_emote(const Emote& m) {
  if (!valid_player_or_self(m.player_number) || m.id == 0 || m.id > kMaxEmoteId) return Error::bad_value;
  return Error::none;
}

Error encode_body(const Emote& m, Writer& w) {
  COOP_TRY(check_emote(m));
  w.u8(m.player_number);
  w.u8(m.id);
  return Error::none;
}

Error decode_body(Reader& r, Emote& m) {
  m = Emote{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.id));
  return check_emote(m);
}

// REPORT_OFFER: u8 player, 16 x u8 id (never all zero).
Error check_report_offer(const ReportOffer& m) {
  const bool none = std::all_of(m.id.begin(), m.id.end(), [](std::uint8_t b) { return b == 0; });
  return !valid_player_or_self(m.player_number) || none ? Error::bad_value : Error::none;
}

Error encode_body(const ReportOffer& m, Writer& w) {
  COOP_TRY(check_report_offer(m));
  w.u8(m.player_number);
  for (const std::uint8_t b : m.id) w.u8(b);
  return Error::none;
}

Error decode_body(Reader& r, ReportOffer& m) {
  m = ReportOffer{};
  COOP_READ(r.u8(m.player_number));
  for (std::uint8_t& b : m.id) COOP_READ(r.u8(b));
  return check_report_offer(m);
}

// BOSS_HEART: u8 player, u8 boss (0 to 15), u8 given (0, 1), u32 max life (1 to 80).
Error check_boss_heart(const BossHeart& m) {
  if (!valid_player_or_self(m.player_number) || m.boss > kMaxSceneBoss || m.max_life < 1 ||
      m.max_life > kMaxBossHeartLife) {
    return Error::bad_value;
  }
  return Error::none;
}

Error encode_body(const BossHeart& m, Writer& w) {
  COOP_TRY(check_boss_heart(m));
  w.u8(m.player_number);
  w.u8(m.boss);
  w.u8(m.given ? 1 : 0);
  w.u32(static_cast<std::uint32_t>(m.max_life));
  return Error::none;
}

Error decode_body(Reader& r, BossHeart& m) {
  m = BossHeart{};
  std::uint8_t given = 0;
  std::uint32_t max_life = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.boss));
  COOP_READ(r.u8(given));
  COOP_READ(r.u32(max_life));
  if (given > 1 || max_life > static_cast<std::uint32_t>(kMaxBossHeartLife)) return Error::bad_value;
  m.given = given == 1;
  m.max_life = static_cast<std::int32_t>(max_life);
  return check_boss_heart(m);
}

// SIGN_CUT: head, u16 count, then count x (u64 key, u64 value).
Error check_sign_cut(const SignCut& m) {
  COOP_TRY(check_world(m.player_number, m.scene, m.hash));
  if (m.words.empty() || m.words.size() > kMaxSignCutWords) return Error::bad_value;
  for (const SignWord& w : m.words) {
    const std::uint64_t region = w.key >> 32;
    const std::uint64_t offset = w.key & 0xffffffffu;
    if (region < 2 || region - 2 >= kSignCutEntries || offset >= kSignCutBytes || offset % 8 != 0) {
      return Error::bad_value;
    }
  }
  return Error::none;
}

Error encode_body(const SignCut& m, Writer& w) {
  COOP_TRY(check_sign_cut(m));
  w.u8(m.player_number);
  w.str(m.scene);
  w.u64(m.hash);
  w.u16(static_cast<std::uint16_t>(m.words.size()));
  for (const SignWord& x : m.words) {
    w.u64(x.key);
    w.u64(x.value);
  }
  return Error::none;
}

Error decode_body(Reader& r, SignCut& m) {
  m = SignCut{};
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  COOP_READ(r.u64(m.hash));
  std::uint16_t count = 0;
  COOP_READ(r.u16(count));
  if (count == 0 || count > kMaxSignCutWords) return Error::bad_value;
  m.words.resize(count);
  for (SignWord& x : m.words) {
    COOP_READ(r.u64(x.key));
    COOP_READ(r.u64(x.value));
  }
  return check_sign_cut(m);
}

// DROP_SPAWN: u8 player, object id (made), scene, actor, position, u64 time,
// u8 flags (bits 0 to 2, the others 0); with bit 2 (sourced, protocol 27) the source's object id.
Error encode_body(const DropSpawn& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_object_id(m.id));
  if (m.id.kind != ObjectKind::made) return Error::bad_value;
  COOP_TRY(check_string(m.scene, kMaxSceneChars));
  COOP_TRY(check_string(m.actor, kMaxActorNameChars));
  if (m.scene.empty() || m.actor.empty() || !all_finite(m.position)) return Error::bad_value;
  if ((m.flags & ~(drop_spawn::owned | drop_spawn::again | drop_spawn::sourced)) != 0) return Error::bad_value;
  if ((m.flags & drop_spawn::sourced) != 0) COOP_TRY(check_object_id(m.source));
  w.u8(m.player_number);
  write_object_id(m.id, w);
  w.str(m.scene);
  w.str(m.actor);
  for (float f : m.position) w.f32(f);
  w.u64(m.time_us);
  w.u8(m.flags);
  if ((m.flags & drop_spawn::sourced) != 0) write_object_id(m.source, w);
  return Error::none;
}

Error decode_body(Reader& r, DropSpawn& m) {
  m = DropSpawn{};
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(read_object_id(r, m.id));
  if (m.id.kind != ObjectKind::made) return Error::bad_value;
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  COOP_TRY(r.str(m.actor, kMaxActorNameChars));
  if (m.scene.empty() || m.actor.empty()) return Error::bad_value;
  COOP_TRY(read_floats(r, m.position));
  COOP_READ(r.u64(m.time_us));
  COOP_READ(r.u8(m.flags));
  if ((m.flags & ~(drop_spawn::owned | drop_spawn::again | drop_spawn::sourced)) != 0) return Error::bad_value;
  if ((m.flags & drop_spawn::sourced) != 0) COOP_TRY(read_object_id(r, m.source));
  return Error::none;
}

// DROP_TAKE: u8 player, object id (made, or placed: a bush's loot), u8 reason
// (0 picked up, 1 gone).
Error encode_body(const DropTake& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_object_id(m.id));
  if (static_cast<std::uint8_t>(m.reason) > static_cast<std::uint8_t>(DropTakeReason::gone)) {
    return Error::bad_value;
  }
  w.u8(m.player_number);
  write_object_id(m.id, w);
  w.u8(static_cast<std::uint8_t>(m.reason));
  return Error::none;
}

Error decode_body(Reader& r, DropTake& m) {
  m = DropTake{};
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(read_object_id(r, m.id));
  std::uint8_t reason = 0;
  COOP_READ(r.u8(reason));
  if (reason > static_cast<std::uint8_t>(DropTakeReason::gone)) return Error::bad_value;
  m.reason = static_cast<DropTakeReason>(reason);
  return Error::none;
}

// DROP_ASK: u8 player, scene.
Error encode_body(const DropAsk& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_string(m.scene, kMaxSceneChars));
  if (m.scene.empty()) return Error::bad_value;
  w.u8(m.player_number);
  w.str(m.scene);
  return Error::none;
}

Error decode_body(Reader& r, DropAsk& m) {
  m = DropAsk{};
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  if (m.scene.empty()) return Error::bad_value;
  return Error::none;
}

// PVP_MODE: u8 set by (0 server, 1 to 4), u8 mode (0 off, 1 on).
Error encode_body(const PvpMode& m, Writer& w) {
  if (m.set_by > kMaxPlayers) return Error::bad_value;
  w.u8(m.set_by);
  w.u8(m.on ? 1 : 0);
  return Error::none;
}

Error decode_body(Reader& r, PvpMode& m) {
  m = PvpMode{};
  std::uint8_t mode = 0;
  COOP_READ(r.u8(m.set_by));
  COOP_READ(r.u8(mode));
  if (m.set_by > kMaxPlayers || mode > 1) return Error::bad_value;
  m.on = mode == 1;
  return Error::none;
}

// PARTY_WAIT_MODE: u8 set by (0 server, else a player), u8 mode (0 off, 1 on).
Error encode_body(const PartyWaitMode& m, Writer& w) {
  if (m.set_by > kMaxPlayers) return Error::bad_value;
  w.u8(m.set_by);
  w.u8(m.on ? 1 : 0);
  return Error::none;
}

Error decode_body(Reader& r, PartyWaitMode& m) {
  m = PartyWaitMode{};
  std::uint8_t mode = 0;
  COOP_READ(r.u8(m.set_by));
  COOP_READ(r.u8(mode));
  if (m.set_by > kMaxPlayers || mode > 1) return Error::bad_value;
  m.on = mode == 1;
  return Error::none;
}

// LOBBY_ACTION: u8 action (1 to kMaxLobbyAction), u8 target (1 to kMaxPlayers).
Error encode_body(const LobbyAction& m, Writer& w) {
  const auto action = static_cast<std::uint8_t>(m.action);
  if (action == 0 || action > kMaxLobbyAction || !valid_player(m.target)) return Error::bad_value;
  w.u8(action);
  w.u8(m.target);
  return Error::none;
}

Error decode_body(Reader& r, LobbyAction& m) {
  m = LobbyAction{};
  std::uint8_t action = 0;
  COOP_READ(r.u8(action));
  COOP_READ(r.u8(m.target));
  if (action == 0 || action > kMaxLobbyAction || !valid_player(m.target)) return Error::bad_value;
  m.action = static_cast<LobbyActionKind>(action);
  return Error::none;
}

// LOBBY_MUTES: u8 player (1 to kMaxPlayers), u8 flags (lobby_mute bits; unknown kept).
Error encode_body(const LobbyMutes& m, Writer& w) {
  if (!valid_player(m.player)) return Error::bad_value;
  w.u8(m.player);
  w.u8(m.flags);
  return Error::none;
}

Error decode_body(Reader& r, LobbyMutes& m) {
  m = LobbyMutes{};
  COOP_READ(r.u8(m.player));
  COOP_READ(r.u8(m.flags));
  if (!valid_player(m.player)) return Error::bad_value;
  return Error::none;
}

// LOBBY_RESULT: u8 action, u8 target (as LOBBY_ACTION's), u8 result (raw kept).
Error encode_body(const LobbyResult& m, Writer& w) {
  const auto action = static_cast<std::uint8_t>(m.action);
  if (action == 0 || action > kMaxLobbyAction || !valid_player(m.target)) return Error::bad_value;
  w.u8(action);
  w.u8(m.target);
  w.u8(static_cast<std::uint8_t>(m.result));
  return Error::none;
}

Error decode_body(Reader& r, LobbyResult& m) {
  m = LobbyResult{};
  std::uint8_t action = 0;
  std::uint8_t result = 0;
  COOP_READ(r.u8(action));
  COOP_READ(r.u8(m.target));
  COOP_READ(r.u8(result));
  if (action == 0 || action > kMaxLobbyAction || !valid_player(m.target)) return Error::bad_value;
  m.action = static_cast<LobbyActionKind>(action);
  m.result = static_cast<LobbyResultCode>(result);
  return Error::none;
}

// LOBBY_BANS: u8 flags, u16 total, u16 first, u8 row count, then each row: u8 kind, u16 number, i32 day, u8 why,
// u8 ids, u8 flags, name (1 to kMaxBanRowNameChars), other (0 to kMaxBanRowNameChars). Raw kinds and whys kept.
Error encode_body(const LobbyBans& m, Writer& w) {
  if (m.rows.size() > kMaxBanPageRows + kMaxTurnedAwayRows) return Error::bad_value;
  for (const LobbyBanRow& row : m.rows) {
    if (row.name.empty()) return Error::bad_value;
    COOP_TRY(check_string(row.name, kMaxBanRowNameChars));
    COOP_TRY(check_string(row.other, kMaxBanRowNameChars));
  }
  w.u8(m.flags);
  w.u16(m.total);
  w.u16(m.first);
  w.u8(static_cast<std::uint8_t>(m.rows.size()));
  for (const LobbyBanRow& row : m.rows) {
    w.u8(static_cast<std::uint8_t>(row.kind));
    w.u16(row.number);
    w.u32(static_cast<std::uint32_t>(row.day));
    w.u8(static_cast<std::uint8_t>(row.why));
    w.u8(row.ids);
    w.u8(row.flags);
    w.str(row.name);
    w.str(row.other);
  }
  return Error::none;
}

Error decode_body(Reader& r, LobbyBans& m) {
  m = LobbyBans{};
  std::uint8_t count = 0;
  COOP_READ(r.u8(m.flags));
  COOP_READ(r.u16(m.total));
  COOP_READ(r.u16(m.first));
  COOP_READ(r.u8(count));
  if (count > kMaxBanPageRows + kMaxTurnedAwayRows) return Error::bad_value;
  m.rows.resize(count);
  for (LobbyBanRow& row : m.rows) {
    std::uint8_t kind = 0;
    std::uint8_t why = 0;
    std::uint32_t day = 0;
    COOP_READ(r.u8(kind));
    COOP_READ(r.u16(row.number));
    COOP_READ(r.u32(day));
    COOP_READ(r.u8(why));
    COOP_READ(r.u8(row.ids));
    COOP_READ(r.u8(row.flags));
    COOP_TRY(r.str(row.name, kMaxBanRowNameChars));
    COOP_TRY(r.str(row.other, kMaxBanRowNameChars));
    if (row.name.empty()) return Error::bad_value;
    row.kind = static_cast<BanRowKind>(kind);
    row.why = static_cast<BanWhy>(why);
    row.day = static_cast<std::int32_t>(day);
  }
  return Error::none;
}

// LOBBY_BAN_EDIT: u8 op (raw kept), u16 number, name (0 to kMaxBanRowNameChars).
Error encode_body(const LobbyBanEdit& m, Writer& w) {
  COOP_TRY(check_string(m.name, kMaxBanRowNameChars));
  w.u8(static_cast<std::uint8_t>(m.op));
  w.u16(m.number);
  w.str(m.name);
  return Error::none;
}

Error decode_body(Reader& r, LobbyBanEdit& m) {
  m = LobbyBanEdit{};
  std::uint8_t op = 0;
  COOP_READ(r.u8(op));
  COOP_READ(r.u16(m.number));
  COOP_TRY(r.str(m.name, kMaxBanRowNameChars));
  m.op = static_cast<LobbyBanOp>(op);
  return Error::none;
}

// JOIN_KNOCK: u32 knock (not 0), u16 wait (0 to kMaxKnockWaitSeconds), u8 flags
// (unknown bits kept), nickname (1 to kMaxNicknameChars).
Error encode_body(const JoinKnock& m, Writer& w) {
  if (m.knock == 0 || m.wait_s > kMaxKnockWaitSeconds || m.nickname.empty()) return Error::bad_value;
  COOP_TRY(check_string(m.nickname, kMaxNicknameChars));
  w.u32(m.knock);
  w.u16(m.wait_s);
  w.u8(m.flags);
  w.str(m.nickname);
  return Error::none;
}

Error decode_body(Reader& r, JoinKnock& m) {
  m = JoinKnock{};
  COOP_READ(r.u32(m.knock));
  COOP_READ(r.u16(m.wait_s));
  COOP_READ(r.u8(m.flags));
  COOP_TRY(r.str(m.nickname, kMaxNicknameChars));
  if (m.knock == 0 || m.wait_s > kMaxKnockWaitSeconds || m.nickname.empty()) return Error::bad_value;
  return Error::none;
}

// HOST_ID: 32-byte host key, 64-byte signature.
Error encode_body(const HostId& m, Writer& w) {
  w.bytes(m.host_key.data(), m.host_key.size());
  w.bytes(m.signature.data(), m.signature.size());
  return Error::none;
}

Error decode_body(Reader& r, HostId& m) {
  m = HostId{};
  COOP_TRY(read_array(r, m.host_key));
  return read_array(r, m.signature);
}

bool player_id_size_ok(std::size_t n) {
  return n >= kMinSealedPlayerIdBytes && n <= kMaxSealedPlayerIdBytes && (n - kMinSealedPlayerIdBytes) % kPcPartBytes == 0;
}

// PLAYER_ID: the sealed body, all of it (kMinSealedPlayerIdBytes + 16 a PC part, at most two).
Error encode_body(const PlayerId& m, Writer& w) {
  if (!player_id_size_ok(m.sealed.size())) return Error::bad_value;
  w.bytes(m.sealed.data(), m.sealed.size());
  return Error::none;
}

Error decode_body(Reader& r, PlayerId& m) {
  m = PlayerId{};
  if (!player_id_size_ok(r.left())) return Error::bad_value;
  m.sealed.resize(r.left());
  for (std::uint8_t& b : m.sealed) COOP_READ(r.u8(b));
  return Error::none;
}

// JOIN_ALLOW: u32 knock (not 0), u8 allow (0 or 1), u8 remember (0 or 1).
Error encode_body(const JoinAllow& m, Writer& w) {
  if (m.knock == 0) return Error::bad_value;
  w.u32(m.knock);
  w.u8(m.allow ? 1 : 0);
  w.u8(m.remember ? 1 : 0);
  return Error::none;
}

Error encode_body(const BombTake& m, Writer& w) {
  COOP_TRY(check_object_id(m.id));
  if (m.id.kind != ObjectKind::made) return Error::bad_value;
  write_object_id(m.id, w);
  w.u16(m.epoch);
  return Error::none;
}

Error decode_body(Reader& r, BombTake& m) {
  m = BombTake{};
  COOP_TRY(read_object_id(r, m.id));
  if (m.id.kind != ObjectKind::made) return Error::bad_value;
  COOP_READ(r.u16(m.epoch));
  return Error::none;
}

Error encode_body(const BombShare& m, Writer& w) {
  w.u8(m.on ? 1 : 0);
  return Error::none;
}

Error decode_body(Reader& r, BombShare& m) {
  m = BombShare{};
  std::uint8_t on = 0;
  COOP_READ(r.u8(on));
  if (on > 1) return Error::bad_value;
  m.on = on != 0;
  return Error::none;
}

// LIFT_ASK: u8 player, u8 lifted (1 to 4, not the player), u16 lift (the lift's number; lift-model: always
// written; a body without it, from a game before it, reads as 0).
Error encode_body(const LiftAsk& m, Writer& w) {
  if (!valid_player_or_self(m.player_number) || !valid_player(m.lifted) || m.lifted == m.player_number) {
    return Error::bad_value;
  }
  w.u8(m.player_number);
  w.u8(m.lifted);
  w.u16(m.lift);
  return Error::none;
}

Error decode_body(Reader& r, LiftAsk& m) {
  m = LiftAsk{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.lifted));
  if (r.left() != 0) COOP_READ(r.u16(m.lift));
  if (!valid_player_or_self(m.player_number) || !valid_player(m.lifted) || m.lifted == m.player_number) {
    return Error::bad_value;
  }
  return Error::none;
}

// LIFT_ANSWER: u8 player, u8 lifter (1 to 4, not the player), u8 refusal (0 to 7), u16 lift (as LIFT_ASK's).
Error encode_body(const LiftAnswer& m, Writer& w) {
  const auto refusal = static_cast<std::uint8_t>(m.refusal);
  if (!valid_player_or_self(m.player_number) || !valid_player(m.lifter) || m.lifter == m.player_number ||
      refusal > kLiftRefusalMax) {
    return Error::bad_value;
  }
  w.u8(m.player_number);
  w.u8(m.lifter);
  w.u8(refusal);
  w.u16(m.lift);
  return Error::none;
}

Error decode_body(Reader& r, LiftAnswer& m) {
  m = LiftAnswer{};
  std::uint8_t refusal = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.lifter));
  COOP_READ(r.u8(refusal));
  if (r.left() != 0) COOP_READ(r.u16(m.lift));
  if (!valid_player_or_self(m.player_number) || !valid_player(m.lifter) || m.lifter == m.player_number ||
      refusal > kLiftRefusalMax) {
    return Error::bad_value;
  }
  m.refusal = static_cast<LiftRefusal>(refusal);
  return Error::none;
}

// LIFT_PLACE: u8 player, u8 lifted (1 to 4, not the player), u8 phase (1 to 3), 3 x f32 place, u16 lift (as
// LIFT_ASK's), then only on a throw's flying place 3 x f32 velocity (lift-throw-0131-2; a body without it is a plain
// place, as every game before it sends); or only on a held place (lift-view-0131) 3 x f32 hold offset and 2 x f32
// hold facing (right, forward; about unit length).
bool lift_hold_ok(const LiftHold& h) {
  if (!all_finite(h.offset) || !all_finite(h.facing) || h.facing[1] != 0.0f) return false;
  const float len2 = h.facing[0] * h.facing[0] + h.facing[2] * h.facing[2];
  return len2 >= 0.81f && len2 <= 1.21f;  // a unit facing, rounded
}

Error encode_body(const LiftPlace& m, Writer& w) {
  const auto phase = static_cast<std::uint8_t>(m.phase);
  if (!valid_player_or_self(m.player_number) || !valid_player(m.lifted) || m.lifted == m.player_number ||
      phase == 0 || phase > kLiftPhaseMax || !all_finite(m.position) ||
      (m.velocity && (m.phase != LiftPhase::flying || !all_finite(*m.velocity))) ||
      (m.hold && (m.phase != LiftPhase::held || !lift_hold_ok(*m.hold)))) {
    return Error::bad_value;
  }
  w.u8(m.player_number);
  w.u8(m.lifted);
  w.u8(phase);
  for (float f : m.position) w.f32(f);
  w.u16(m.lift);
  if (m.velocity) {
    for (float f : *m.velocity) w.f32(f);
  }
  if (m.hold) {
    for (float f : m.hold->offset) w.f32(f);
    w.f32(m.hold->facing[0]);
    w.f32(m.hold->facing[2]);
  }
  return Error::none;
}

Error decode_body(Reader& r, LiftPlace& m) {
  m = LiftPlace{};
  std::uint8_t phase = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.lifted));
  COOP_READ(r.u8(phase));
  for (float& f : m.position) COOP_READ(r.f32(f));
  if (r.left() != 0) COOP_READ(r.u16(m.lift));
  if (r.left() != 0 && phase == static_cast<std::uint8_t>(LiftPhase::held)) {
    LiftHold h{};
    for (float& f : h.offset) COOP_READ(r.f32(f));
    COOP_READ(r.f32(h.facing[0]));
    COOP_READ(r.f32(h.facing[2]));
    h.facing[1] = 0.0f;
    m.hold = h;
  } else if (r.left() != 0) {
    Vec3 v{};
    for (float& f : v) COOP_READ(r.f32(f));
    m.velocity = v;
  }
  if (!valid_player_or_self(m.player_number) || !valid_player(m.lifted) || m.lifted == m.player_number ||
      phase == 0 || phase > kLiftPhaseMax || !all_finite(m.position) ||
      (m.velocity && (phase != static_cast<std::uint8_t>(LiftPhase::flying) || !all_finite(*m.velocity))) ||
      (m.hold && !lift_hold_ok(*m.hold))) {
    return Error::bad_value;
  }
  m.phase = static_cast<LiftPhase>(phase);
  return Error::none;
}

// LIFT_SHARE: u8 on (0 or 1).
Error encode_body(const LiftShare& m, Writer& w) {
  w.u8(m.on ? 1 : 0);
  return Error::none;
}

Error decode_body(Reader& r, LiftShare& m) {
  m = LiftShare{};
  std::uint8_t on = 0;
  COOP_READ(r.u8(on));
  if (on > 1) return Error::bad_value;
  m.on = on != 0;
  return Error::none;
}

// PVP_STRIKE: u8 player, u8 victim (1 to 16, not the player), u32 seq, u64
// seen_us, 11 x u32 kind, s32 amount (0 to 80), u8 source (1 to 4), object
// id (10 bytes), 3 x 3 x f32 at, copy_at, from (finite).
// A shot or blast names the attacker's own made object; the others name none.
bool strike_object_ok(const PvpStrike& m) {
  const bool thrown = m.source == PvpSource::shot || m.source == PvpSource::blast;
  if (!thrown) return m.object == ObjectId{};
  return m.object.kind == ObjectKind::made && check_object_id(m.object) == Error::none &&
         (m.player_number == kPlayerSelf || m.object.maker == m.player_number);
}

bool valid_strike(const PvpStrike& m) {
  const auto source = static_cast<std::uint8_t>(m.source);
  return valid_player_or_self(m.player_number) && valid_player(m.victim) && m.victim != m.player_number &&
         m.amount >= 0 && m.amount <= kMaxPvpLife && source >= 1 && source <= kPvpSourceMax &&
         all_finite(m.at) && all_finite(m.copy_at) && all_finite(m.from) && strike_object_ok(m);
}

Error encode_body(const PvpStrike& m, Writer& w) {
  if (!valid_strike(m)) return Error::bad_value;
  w.u8(m.player_number);
  w.u8(m.victim);
  w.u32(m.seq);
  w.u64(m.seen_us);
  for (std::uint32_t k : m.kind) w.u32(k);
  w.u32(static_cast<std::uint32_t>(m.amount));
  w.u8(static_cast<std::uint8_t>(m.source));
  write_object_id(m.object, w);
  for (float f : m.at) w.f32(f);
  for (float f : m.copy_at) w.f32(f);
  for (float f : m.from) w.f32(f);
  return Error::none;
}

Error decode_body(Reader& r, PvpStrike& m) {
  m = PvpStrike{};
  std::uint32_t amount = 0;
  std::uint8_t source = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.victim));
  COOP_READ(r.u32(m.seq));
  COOP_READ(r.u64(m.seen_us));
  for (std::uint32_t& k : m.kind) COOP_READ(r.u32(k));
  COOP_READ(r.u32(amount));
  COOP_READ(r.u8(source));
  if (const Error e = read_object_id(r, m.object); e != Error::none) return e;
  for (float& f : m.at) COOP_READ(r.f32(f));
  for (float& f : m.copy_at) COOP_READ(r.f32(f));
  for (float& f : m.from) COOP_READ(r.f32(f));
  if (amount > static_cast<std::uint32_t>(kMaxPvpLife)) return Error::bad_value;
  m.amount = static_cast<std::int32_t>(amount);
  m.source = static_cast<PvpSource>(source);
  return valid_strike(m) ? Error::none : Error::bad_value;
}

// PVP_RESULT: u8 player, u8 attacker (1 to 16, not the player), u32 seq, u8
// outcome (0 to 6), s32 amount (0 to 80), s32 life (0 to 80), 11 x u32 kind,
// 3 x f32 at (finite).
bool valid_result(const PvpResult& m) {
  return valid_player_or_self(m.player_number) && valid_player(m.attacker) && m.attacker != m.player_number &&
         static_cast<std::uint8_t>(m.outcome) <= kPvpOutcomeMax && m.amount >= 0 && m.amount <= kMaxPvpLife &&
         m.life >= 0 && m.life <= kMaxPvpLife && all_finite(m.at);
}

Error encode_body(const PvpResult& m, Writer& w) {
  if (!valid_result(m)) return Error::bad_value;
  w.u8(m.player_number);
  w.u8(m.attacker);
  w.u32(m.seq);
  w.u8(static_cast<std::uint8_t>(m.outcome));
  w.u32(static_cast<std::uint32_t>(m.amount));
  w.u32(static_cast<std::uint32_t>(m.life));
  for (std::uint32_t k : m.kind) w.u32(k);
  for (float f : m.at) w.f32(f);
  return Error::none;
}

Error decode_body(Reader& r, PvpResult& m) {
  m = PvpResult{};
  std::uint8_t outcome = 0;
  std::uint32_t amount = 0;
  std::uint32_t life = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.attacker));
  COOP_READ(r.u32(m.seq));
  COOP_READ(r.u8(outcome));
  COOP_READ(r.u32(amount));
  COOP_READ(r.u32(life));
  for (std::uint32_t& k : m.kind) COOP_READ(r.u32(k));
  for (float& f : m.at) COOP_READ(r.f32(f));
  if (outcome > kPvpOutcomeMax || amount > static_cast<std::uint32_t>(kMaxPvpLife) ||
      life > static_cast<std::uint32_t>(kMaxPvpLife)) {
    return Error::bad_value;
  }
  m.outcome = static_cast<PvpOutcome>(outcome);
  m.amount = static_cast<std::int32_t>(amount);
  m.life = static_cast<std::int32_t>(life);
  return valid_result(m) ? Error::none : Error::bad_value;
}

// PVP_NATIVE: u8 player, u8 on (0 or 1).
// HORSE_HIT: u8 player, u8 owner (1 to 16, not the player), u32 seq, s32 amount (0 or more), 38 x u32 record,
// 3 x f32 at, 3 x f32 from (finite).
bool valid_horse_hit(const HorseHit& m) {
  return valid_player_or_self(m.player_number) && valid_player(m.owner) && m.owner != m.player_number &&
         m.amount >= 0 && all_finite(m.at) && all_finite(m.from);
}

Error encode_body(const HorseHit& m, Writer& w) {
  if (!valid_horse_hit(m)) return Error::bad_value;
  w.u8(m.player_number);
  w.u8(m.owner);
  w.u32(m.seq);
  w.u32(static_cast<std::uint32_t>(m.amount));
  for (std::uint32_t v : m.record) w.u32(v);
  for (float f : m.at) w.f32(f);
  for (float f : m.from) w.f32(f);
  return Error::none;
}

Error decode_body(Reader& r, HorseHit& m) {
  m = HorseHit{};
  std::uint32_t amount = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.owner));
  COOP_READ(r.u32(m.seq));
  COOP_READ(r.u32(amount));
  for (std::uint32_t& v : m.record) COOP_READ(r.u32(v));
  for (float& f : m.at) COOP_READ(r.f32(f));
  for (float& f : m.from) COOP_READ(r.f32(f));
  m.amount = static_cast<std::int32_t>(amount);
  return valid_horse_hit(m) ? Error::none : Error::bad_value;
}

Error encode_body(const PvpNative& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  w.u8(m.player_number);
  w.u8(m.on ? 1 : 0);
  return Error::none;
}

Error decode_body(Reader& r, PvpNative& m) {
  m = PvpNative{};
  std::uint8_t on = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(on));
  if (!valid_player_or_self(m.player_number) || on > 1) return Error::bad_value;
  m.on = on != 0;
  return Error::none;
}

// PLAYER_FORM: u8 player, u32 epoch (not 0), u8 on (0 or 1), kind, scene (strings). On: both 1 to 64 characters;
// off: kind empty, scene empty or 1 to 64.
Error check_player_form(const PlayerForm& m) {
  if (!valid_player_or_self(m.player_number) || m.epoch == 0) return Error::bad_value;
  if (m.on ? (m.kind.empty() || m.scene.empty()) : !m.kind.empty()) return Error::bad_value;
  COOP_TRY(check_string(m.kind, kMaxActorNameChars));
  return check_string(m.scene, kMaxSceneChars);
}

Error encode_body(const PlayerForm& m, Writer& w) {
  COOP_TRY(check_player_form(m));
  w.u8(m.player_number);
  w.u32(m.epoch);
  w.u8(m.on ? 1 : 0);
  w.str(m.kind);
  w.str(m.scene);
  return Error::none;
}

Error decode_body(Reader& r, PlayerForm& m) {
  m = PlayerForm{};
  std::uint8_t on = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u32(m.epoch));
  COOP_READ(r.u8(on));
  if (on > 1) return Error::bad_value;
  m.on = on != 0;
  COOP_TRY(r.str(m.kind, kMaxActorNameChars));
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  return check_player_form(m);
}

// FORM_MOVES: u8 player, u32 epoch (not 0), u32 seq, u8 count (0 to kMaxBossChanges), then per move u32 seq, the
// action as component 20 writes it (write_boss_action) and its variation (string, empty: the plain command;
// design-form-actions-all P2). Seqs rising, none 0, none above seq; floats finite; names ValidVariantName.
Error check_form_moves(const FormMoves& m) {
  if (!valid_player_or_self(m.player_number) || m.epoch == 0) return Error::bad_value;
  if (m.recent.size() > kMaxBossChanges) return Error::bad_value;
  std::uint32_t before = 0;
  for (const FormMove& move : m.recent) {
    if (move.seq == 0 || move.seq <= before || move.seq > m.seq) return Error::bad_value;
    before = move.seq;
    for (const auto& p : move.action.places) {
      if (p && !all_finite(*p)) return Error::bad_value;
    }
    if (move.action.extra && !all_finite(*move.action.extra)) return Error::bad_value;
    if (!ValidVariantName(move.variant)) return Error::bad_value;
  }
  return Error::none;
}

Error encode_body(const FormMoves& m, Writer& w) {
  COOP_TRY(check_form_moves(m));
  w.u8(m.player_number);
  w.u32(m.epoch);
  w.u32(m.seq);
  w.u8(static_cast<std::uint8_t>(m.recent.size()));
  for (const FormMove& move : m.recent) {
    w.u32(move.seq);
    write_boss_action(move.action, w);
    w.str(move.variant);
  }
  return Error::none;
}

Error decode_body(Reader& r, FormMoves& m) {
  m = FormMoves{};
  std::uint8_t count = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u32(m.epoch));
  COOP_READ(r.u32(m.seq));
  COOP_READ(r.u8(count));
  if (count > kMaxBossChanges) return Error::bad_value;
  m.recent.resize(count);
  for (FormMove& move : m.recent) {
    COOP_READ(r.u32(move.seq));
    COOP_TRY(read_boss_action(r, move.action));
    COOP_TRY(r.str(move.variant, kMaxBossVariantChars));
  }
  return check_form_moves(m);
}

// KILL_CREDIT: u8 player, u8 killer (1 to kMaxPlayers, not the player when both are known), enemy (string 1 to 64).
Error check_kill_credit(const KillCredit& m) {
  if (!valid_player_or_self(m.player_number) || !valid_player(m.killer) || m.killer == m.player_number ||
      m.enemy.empty()) {
    return Error::bad_value;
  }
  return check_string(m.enemy, kMaxActorNameChars);
}

Error encode_body(const KillCredit& m, Writer& w) {
  COOP_TRY(check_kill_credit(m));
  w.u8(m.player_number);
  w.u8(m.killer);
  w.str(m.enemy);
  return Error::none;
}

Error decode_body(Reader& r, KillCredit& m) {
  m = KillCredit{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.killer));
  COOP_TRY(r.str(m.enemy, kMaxActorNameChars));
  return check_kill_credit(m);
}

// KILL_OWED: u8 player, u8 to (1 to kMaxPlayers, not the player when both are known), u64 stream (not 0), u32 seq (not
// 0), u8 settled (0 or 1), enemy (string 1 to 64).
Error check_kill_owed(const KillOwed& m) {
  if (!valid_player_or_self(m.player_number) || !valid_player(m.to) || m.to == m.player_number || m.stream == 0 ||
      m.seq == 0 || m.enemy.empty()) {
    return Error::bad_value;
  }
  return check_string(m.enemy, kMaxActorNameChars);
}

Error encode_body(const KillOwed& m, Writer& w) {
  COOP_TRY(check_kill_owed(m));
  w.u8(m.player_number);
  w.u8(m.to);
  w.u64(m.stream);
  w.u32(m.seq);
  w.u8(m.settled ? 1 : 0);
  w.str(m.enemy);
  return Error::none;
}

Error decode_body(Reader& r, KillOwed& m) {
  m = KillOwed{};
  std::uint8_t settled = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.to));
  COOP_READ(r.u64(m.stream));
  COOP_READ(r.u32(m.seq));
  COOP_READ(r.u8(settled));
  if (settled > 1) return Error::bad_value;
  m.settled = settled == 1;
  COOP_TRY(r.str(m.enemy, kMaxActorNameChars));
  return check_kill_owed(m);
}

// GRAB_STATE: u8 player, u8 holder (1 to kMaxPlayers, not the player when both are known), u32 epoch (not 0), u16 seq,
// u8 flags (bit 0 on, bits 1-3 the end, 0 while on; bits 4-7 0).
Error check_grab_state(const GrabState& m) {
  if (!valid_player_or_self(m.player_number) || !valid_player(m.holder) || m.holder == m.player_number ||
      m.epoch == 0 || (m.flags & 0xF0) != 0 || (m.On() && m.End() != GrabEnd::none) ||
      static_cast<std::uint8_t>(m.End()) > static_cast<std::uint8_t>(GrabEnd::ended_here)) {
    return Error::bad_value;
  }
  return Error::none;
}

Error encode_body(const GrabState& m, Writer& w) {
  COOP_TRY(check_grab_state(m));
  w.u8(m.player_number);
  w.u8(m.holder);
  w.u32(m.epoch);
  w.u16(m.seq);
  w.u8(m.flags);
  return Error::none;
}

Error decode_body(Reader& r, GrabState& m) {
  m = GrabState{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.holder));
  COOP_READ(r.u32(m.epoch));
  COOP_READ(r.u16(m.seq));
  COOP_READ(r.u8(m.flags));
  return check_grab_state(m);
}

// ---------------------------------------------------------------- Heroes vs Villains (580 to 584)

// SIDE_PICK: u8 side (0, 1 or kHvSideOther).
Error encode_body(const SidePick& m, Writer& w) {
  if (m.side > kHvSideOther) return Error::bad_value;
  w.u8(m.side);
  return Error::none;
}

Error decode_body(Reader& r, SidePick& m) {
  m = SidePick{};
  COOP_READ(r.u8(m.side));
  return m.side > kHvSideOther ? Error::bad_value : Error::none;
}

// HV_SCORE: u8 count (0 to kMaxPlayers), then per player u8 player (each once), u8 banished, u8 taken out.
Error check_hv_score(const HvScore& m) {
  if (m.players.size() > kMaxPlayers) return Error::bad_value;
  std::uint32_t seen = 0;
  for (const ScoreEntry& e : m.players) {
    if (!valid_player(e.player) || (seen & (1u << e.player)) != 0) return Error::bad_value;
    seen |= 1u << e.player;
  }
  return Error::none;
}

Error encode_body(const HvScore& m, Writer& w) {
  COOP_TRY(check_hv_score(m));
  w.u8(static_cast<std::uint8_t>(m.players.size()));
  for (const ScoreEntry& e : m.players) {
    w.u8(e.player);
    w.u8(e.banished);
    w.u8(e.taken_out);
  }
  return Error::none;
}

Error decode_body(Reader& r, HvScore& m) {
  m = HvScore{};
  std::uint8_t count = 0;
  COOP_READ(r.u8(count));
  if (count > kMaxPlayers) return Error::bad_value;
  m.players.resize(count);
  for (ScoreEntry& e : m.players) {
    COOP_READ(r.u8(e.player));
    COOP_READ(r.u8(e.banished));
    COOP_READ(r.u8(e.taken_out));
  }
  return check_hv_score(m);
}

// HV_READY: u8 bits (kHvReadySpirit | kHvReadyKinds), u8 kinds missing (0 to kHvKindsCount).
Error encode_body(const HvReady& m, Writer& w) {
  if ((m.bits & ~0x03u) != 0) return Error::bad_value;
  w.u8(m.bits);
  w.u8(m.kinds_missing);
  return Error::none;
}

Error decode_body(Reader& r, HvReady& m) {
  m = HvReady{};
  COOP_READ(r.u8(m.bits));
  COOP_READ(r.u8(m.kinds_missing));
  return (m.bits & ~0x03u) != 0 ? Error::bad_value : Error::none;
}

// HV_PREFLIGHT: u8 session bits (0 to 0x0f), u8 count (0 to kMaxPlayers), per player u8 player (each once), u16 bits
// (0 to 0x7f).
Error check_hv_preflight(const HvPreflight& m) {
  if ((m.session & ~0x0fu) != 0 || m.players.size() > kMaxPlayers) return Error::bad_value;
  std::uint32_t seen = 0;
  for (const HvPlayerCheck& e : m.players) {
    if (!valid_player(e.player) || (seen & (1u << e.player)) != 0 || (e.bits & ~0x7fu) != 0) return Error::bad_value;
    seen |= 1u << e.player;
  }
  return Error::none;
}

Error encode_body(const HvPreflight& m, Writer& w) {
  COOP_TRY(check_hv_preflight(m));
  w.u8(m.session);
  w.u8(static_cast<std::uint8_t>(m.players.size()));
  for (const HvPlayerCheck& e : m.players) {
    w.u8(e.player);
    w.u16(e.bits);
  }
  return Error::none;
}

Error decode_body(Reader& r, HvPreflight& m) {
  m = HvPreflight{};
  std::uint8_t count = 0;
  COOP_READ(r.u8(m.session));
  COOP_READ(r.u8(count));
  if (count > kMaxPlayers) return Error::bad_value;
  m.players.resize(count);
  for (HvPlayerCheck& e : m.players) {
    COOP_READ(r.u8(e.player));
    COOP_READ(r.u16(e.bits));
  }
  return check_hv_preflight(m);
}

// HV_SETUP: u8 stage (0 to 2), u32 setup number, u8 flags (bit 0), scene and start (0 to kMaxActorNameChars each).
Error check_hv_setup(const HvSetup& m) {
  if (static_cast<std::uint8_t>(m.stage) > static_cast<std::uint8_t>(HvStage::started) || (m.flags & ~0x01u) != 0) {
    return Error::bad_value;
  }
  return Error::none;
}

Error encode_body(const HvSetup& m, Writer& w) {
  COOP_TRY(check_hv_setup(m));
  COOP_TRY(check_string(m.scene, kMaxActorNameChars));
  COOP_TRY(check_string(m.start, kMaxActorNameChars));
  w.u8(static_cast<std::uint8_t>(m.stage));
  w.u32(m.number);
  w.u8(m.flags);
  w.str(m.scene);
  w.str(m.start);
  return Error::none;
}

Error decode_body(Reader& r, HvSetup& m) {
  m = HvSetup{};
  std::uint8_t stage = 0;
  COOP_READ(r.u8(stage));
  m.stage = static_cast<HvStage>(stage);
  COOP_READ(r.u32(m.number));
  COOP_READ(r.u8(m.flags));
  COOP_TRY(r.str(m.scene, kMaxActorNameChars));
  COOP_TRY(r.str(m.start, kMaxActorNameChars));
  return check_hv_setup(m);
}

// SIDE_SET: u8 player (1 to kMaxPlayers), u8 side (0, 1, kHvSideOther).
Error encode_body(const SideSet& m, Writer& w) {
  if (m.player < 1 || m.player > kMaxPlayers || m.side > kHvSideOther) return Error::bad_value;
  w.u8(m.player);
  w.u8(m.side);
  return Error::none;
}

Error decode_body(Reader& r, SideSet& m) {
  m = SideSet{};
  COOP_READ(r.u8(m.player));
  COOP_READ(r.u8(m.side));
  return m.player < 1 || m.player > kMaxPlayers || m.side > kHvSideOther ? Error::bad_value : Error::none;
}

// SIDE_STATE: u8 count (0 to kMaxPlayers), then per player u8 player, u8 side (0, 1), u8 reason (0 to 7); each player
// once.
Error check_side_state(const SideState& m) {
  if (m.players.size() > kMaxPlayers) return Error::bad_value;
  std::uint32_t seen = 0;
  for (const SideEntry& e : m.players) {
    if (!valid_player(e.player) || (seen & (1u << e.player)) != 0 ||
        static_cast<std::uint8_t>(e.side) > static_cast<std::uint8_t>(HvSide::villain) ||
        static_cast<std::uint8_t>(e.reason) > static_cast<std::uint8_t>(SideReason::infected)) {
      return Error::bad_value;
    }
    seen |= 1u << e.player;
  }
  return Error::none;
}

Error encode_body(const SideState& m, Writer& w) {
  COOP_TRY(check_side_state(m));
  w.u8(static_cast<std::uint8_t>(m.players.size()));
  for (const SideEntry& e : m.players) {
    w.u8(e.player);
    w.u8(static_cast<std::uint8_t>(e.side));
    w.u8(static_cast<std::uint8_t>(e.reason));
  }
  return Error::none;
}

Error decode_body(Reader& r, SideState& m) {
  m = SideState{};
  std::uint8_t count = 0;
  COOP_READ(r.u8(count));
  if (count > kMaxPlayers) return Error::bad_value;
  m.players.resize(count);
  for (SideEntry& e : m.players) {
    std::uint8_t side = 0;
    std::uint8_t reason = 0;
    COOP_READ(r.u8(e.player));
    COOP_READ(r.u8(side));
    COOP_READ(r.u8(reason));
    e.side = static_cast<HvSide>(side);
    e.reason = static_cast<SideReason>(reason);
  }
  return check_side_state(m);
}

// POSSESS_ASK: u8 player, object id, kind (string 1 to 64), 3 x f32 place (finite), u16 life.
Error check_possess_ask(const PossessAsk& m) {
  if (!valid_player_or_self(m.player_number) || m.kind.empty() || !all_finite(m.at)) return Error::bad_value;
  COOP_TRY(check_object_id(m.id));
  return check_string(m.kind, kMaxActorNameChars);
}

Error encode_body(const PossessAsk& m, Writer& w) {
  COOP_TRY(check_possess_ask(m));
  w.u8(m.player_number);
  write_object_id(m.id, w);
  w.str(m.kind);
  for (float f : m.at) w.f32(f);
  w.u16(m.life);
  return Error::none;
}

Error decode_body(Reader& r, PossessAsk& m) {
  m = PossessAsk{};
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(read_object_id(r, m.id));
  COOP_TRY(r.str(m.kind, kMaxActorNameChars));
  for (float& f : m.at) COOP_READ(r.f32(f));
  COOP_READ(r.u16(m.life));
  return check_possess_ask(m);
}

// POSSESS_STATE: u8 player, object id, u16 epoch, u8 status (0 to 3), u8 reason (0 to kMaxPossessReason; 0 for
// possessed), u8 killer (died: 0 or a player not the sender; else 0), u16 cooldown in tenths.
Error check_possess_state(const PossessState& m) {
  const auto status = static_cast<std::uint8_t>(m.status);
  const auto reason = static_cast<std::uint8_t>(m.reason);
  if (!valid_player_or_self(m.player_number) || status > static_cast<std::uint8_t>(PossessStatus::refused) ||
      reason > kMaxPossessReason) {
    return Error::bad_value;
  }
  if ((m.status == PossessStatus::possessed && m.reason != PossessReason::none) ||
      (m.status == PossessStatus::refused && m.reason == PossessReason::none)) {
    return Error::bad_value;
  }
  if (m.killer != 0 && (m.status != PossessStatus::died || !valid_player(m.killer) || m.killer == m.player_number)) {
    return Error::bad_value;
  }
  if (m.revealed && m.status != PossessStatus::possessed) return Error::bad_value;
  return check_object_id(m.id);
}

Error encode_body(const PossessState& m, Writer& w) {
  COOP_TRY(check_possess_state(m));
  w.u8(m.player_number);
  write_object_id(m.id, w);
  w.u16(m.epoch);
  w.u8(static_cast<std::uint8_t>(m.status));
  w.u8(static_cast<std::uint8_t>(m.reason));
  w.u8(m.killer);
  w.u16(m.cooldown_tenths);
  w.u8(m.revealed ? 1 : 0);
  return Error::none;
}

Error decode_body(Reader& r, PossessState& m) {
  m = PossessState{};
  std::uint8_t status = 0;
  std::uint8_t reason = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_TRY(read_object_id(r, m.id));
  COOP_READ(r.u16(m.epoch));
  COOP_READ(r.u8(status));
  COOP_READ(r.u8(reason));
  COOP_READ(r.u8(m.killer));
  COOP_READ(r.u16(m.cooldown_tenths));
  std::uint8_t revealed = 0;
  COOP_READ(r.u8(revealed));
  if (revealed > 1) return Error::bad_value;
  m.revealed = revealed == 1;
  m.status = static_cast<PossessStatus>(status);
  m.reason = static_cast<PossessReason>(reason);
  return check_possess_state(m);
}

// MALICE_STATE: u8 player, u16 points (0 to kMaxMalicePoints), u8 ask (0: no answer), u8 reason (0 to kMaxRaiseReason;
// 0 with ask 0).
Error check_malice_state(const MaliceState& m) {
  const auto reason = static_cast<std::uint8_t>(m.reason);
  if (!valid_player(m.player_number) || m.points > kMaxMalicePoints || reason > kMaxRaiseReason ||
      (m.ask == 0 && reason != 0)) {
    return Error::bad_value;
  }
  return Error::none;
}

Error encode_body(const MaliceState& m, Writer& w) {
  COOP_TRY(check_malice_state(m));
  w.u8(m.player_number);
  w.u16(m.points);
  w.u8(m.ask);
  w.u8(static_cast<std::uint8_t>(m.reason));
  return Error::none;
}

Error decode_body(Reader& r, MaliceState& m) {
  m = MaliceState{};
  std::uint8_t reason = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u16(m.points));
  COOP_READ(r.u8(m.ask));
  COOP_READ(r.u8(reason));
  m.reason = static_cast<PossessReason>(reason);
  return check_malice_state(m);
}

// RAISE_ASK: u8 player, u8 ask (not 0), kind (string 1 to 64), 3 x f32 place (finite).
Error check_raise_ask(const RaiseAsk& m) {
  if (!valid_player_or_self(m.player_number) || m.ask == 0 || m.kind.empty() || !all_finite(m.at)) {
    return Error::bad_value;
  }
  return check_string(m.kind, kMaxActorNameChars);
}

Error encode_body(const RaiseAsk& m, Writer& w) {
  COOP_TRY(check_raise_ask(m));
  w.u8(m.player_number);
  w.u8(m.ask);
  w.str(m.kind);
  for (float f : m.at) w.f32(f);
  return Error::none;
}

Error decode_body(Reader& r, RaiseAsk& m) {
  m = RaiseAsk{};
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.ask));
  COOP_TRY(r.str(m.kind, kMaxActorNameChars));
  for (float& f : m.at) COOP_READ(r.f32(f));
  return check_raise_ask(m);
}

// ROUND_STATE: u8 phase (0 to 2), u8 winner (0 to 2; 0 unless ended), u8 goal (0, 1), u16 seconds left (0 to 3600),
// u8 count (0 to kMaxPlayers), then per player u8 player, u8 left; each player once.
Error check_round_state(const RoundState& m) {
  if (static_cast<std::uint8_t>(m.phase) > static_cast<std::uint8_t>(RoundPhase::ended) ||
      static_cast<std::uint8_t>(m.winner) > static_cast<std::uint8_t>(RoundWinner::villains) ||
      static_cast<std::uint8_t>(m.goal) > static_cast<std::uint8_t>(RoundGoal::banish) ||
      (m.winner != RoundWinner::none && m.phase != RoundPhase::ended) || m.seconds_left > kMaxRoundSeconds ||
      m.players.size() > kMaxPlayers) {
    return Error::bad_value;
  }
  std::uint32_t seen = 0;
  for (const RoundEntry& e : m.players) {
    if (!valid_player(e.player) || (seen & (1u << e.player)) != 0) return Error::bad_value;
    seen |= 1u << e.player;
  }
  return Error::none;
}

Error encode_body(const RoundState& m, Writer& w) {
  COOP_TRY(check_round_state(m));
  w.u8(static_cast<std::uint8_t>(m.phase));
  w.u8(static_cast<std::uint8_t>(m.winner));
  w.u8(static_cast<std::uint8_t>(m.goal));
  w.u16(m.seconds_left);
  w.u8(static_cast<std::uint8_t>(m.players.size()));
  for (const RoundEntry& e : m.players) {
    w.u8(e.player);
    w.u8(e.left);
  }
  return Error::none;
}

Error decode_body(Reader& r, RoundState& m) {
  m = RoundState{};
  std::uint8_t phase = 0;
  std::uint8_t winner = 0;
  std::uint8_t goal = 0;
  std::uint8_t count = 0;
  COOP_READ(r.u8(phase));
  COOP_READ(r.u8(winner));
  COOP_READ(r.u8(goal));
  COOP_READ(r.u16(m.seconds_left));
  COOP_READ(r.u8(count));
  if (count > kMaxPlayers) return Error::bad_value;
  m.phase = static_cast<RoundPhase>(phase);
  m.winner = static_cast<RoundWinner>(winner);
  m.goal = static_cast<RoundGoal>(goal);
  m.players.resize(count);
  for (RoundEntry& e : m.players) {
    COOP_READ(r.u8(e.player));
    COOP_READ(r.u8(e.left));
  }
  return check_round_state(m);
}

Error encode_body(const BombAnswer& m, Writer& w) {
  COOP_TRY(check_object_id(m.id));
  const auto refusal = static_cast<std::uint8_t>(m.refusal);
  if (refusal == 0 || refusal > kBombRefusalMax) return Error::bad_value;
  write_object_id(m.id, w);
  w.u16(m.epoch);
  w.u8(refusal);
  return Error::none;
}

Error decode_body(Reader& r, BombAnswer& m) {
  m = BombAnswer{};
  COOP_TRY(read_object_id(r, m.id));
  COOP_READ(r.u16(m.epoch));
  std::uint8_t refusal = 0;
  COOP_READ(r.u8(refusal));
  if (refusal == 0 || refusal > kBombRefusalMax) return Error::bad_value;
  m.refusal = static_cast<BombRefusal>(refusal);
  return Error::none;
}

Error decode_body(Reader& r, JoinAllow& m) {
  m = JoinAllow{};
  std::uint8_t allow = 0;
  std::uint8_t remember = 0;
  COOP_READ(r.u32(m.knock));
  COOP_READ(r.u8(allow));
  COOP_READ(r.u8(remember));
  if (m.knock == 0 || allow > 1 || remember > 1) return Error::bad_value;
  m.allow = allow == 1;
  m.remember = remember == 1;
  return Error::none;
}

// BOSS_DIFFICULTY: u8 players counted (0 to 16), u16 boss life (25 to 1600),
// u16 boss damage (25 to 400), in percent.
Error check_boss_difficulty(const BossDifficulty& m) {
  if (m.players > kMaxPlayers || m.boss_hp_pct < kMinHpPct || m.boss_hp_pct > kMaxBossHpPct ||
      m.boss_damage_pct < kMinDamagePct || m.boss_damage_pct > kMaxBossDamagePct) {
    return Error::bad_value;
  }
  return Error::none;
}
Error encode_body(const BossDifficulty& m, Writer& w) {
  COOP_TRY(check_boss_difficulty(m));
  w.u8(m.players);
  w.u16(m.boss_hp_pct);
  w.u16(m.boss_damage_pct);
  return Error::none;
}
Error decode_body(Reader& r, BossDifficulty& m) {
  m = BossDifficulty{};
  COOP_READ(r.u8(m.players));
  COOP_READ(r.u16(m.boss_hp_pct));
  COOP_READ(r.u16(m.boss_damage_pct));
  return check_boss_difficulty(m);
}

// SCENE_ENEMIES: the scene (empty with 0 only), u16 enemy count in percent (0 none, else 101 to kMaxCountPct).
Error check_scene_enemies(const SceneEnemies& m) {
  if (m.count_pct != 0 && (m.scene.empty() || m.count_pct <= 100 || m.count_pct > kMaxCountPct)) {
    return Error::bad_value;
  }
  return check_string(m.scene, kMaxSceneChars);
}
Error encode_body(const SceneEnemies& m, Writer& w) {
  COOP_TRY(check_scene_enemies(m));
  w.str(m.scene);
  w.u16(m.count_pct);
  return Error::none;
}
Error decode_body(Reader& r, SceneEnemies& m) {
  m = SceneEnemies{};
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  COOP_READ(r.u16(m.count_pct));
  return check_scene_enemies(m);
}

// DIFFICULTY: u8 set by (0 nobody, else a player), u8 scales with players
// (0 or 1), u8 preset, the values in force (u16 life, u16 damage, u16 count in
// percent, within the sliders; u16 boss life, 25 to 1600; u16 boss damage,
// 25 to 400), then the host's Custom level as the same five u16.
Error encode_body(const Difficulty& m, Writer& w) {
  if (m.set_by > kMaxPlayers || static_cast<std::uint8_t>(m.preset) >= kDifficultyPresets ||
      !valid_difficulty(m.values) || !valid_difficulty(m.custom)) {
    return Error::bad_value;
  }
  w.u8(m.set_by);
  w.u8(m.auto_scale ? 1 : 0);
  w.u8(static_cast<std::uint8_t>(m.preset));
  w.u16(m.values.hp_pct);
  w.u16(m.values.damage_pct);
  w.u16(m.values.count_pct);
  w.u16(m.values.boss_hp_pct);
  w.u16(m.values.boss_damage_pct);
  for (const std::uint16_t v : {m.custom.hp_pct, m.custom.damage_pct, m.custom.count_pct, m.custom.boss_hp_pct,
                                m.custom.boss_damage_pct}) {
    w.u16(v);
  }
  return Error::none;
}

Error decode_body(Reader& r, Difficulty& m) {
  m = Difficulty{};
  std::uint8_t automatic = 0;
  std::uint8_t preset = 0;
  COOP_READ(r.u8(m.set_by));
  COOP_READ(r.u8(automatic));
  COOP_READ(r.u8(preset));
  COOP_READ(r.u16(m.values.hp_pct));
  COOP_READ(r.u16(m.values.damage_pct));
  COOP_READ(r.u16(m.values.count_pct));
  COOP_READ(r.u16(m.values.boss_hp_pct));
  COOP_READ(r.u16(m.values.boss_damage_pct));
  COOP_READ(r.u16(m.custom.hp_pct));
  COOP_READ(r.u16(m.custom.damage_pct));
  COOP_READ(r.u16(m.custom.count_pct));
  COOP_READ(r.u16(m.custom.boss_hp_pct));
  COOP_READ(r.u16(m.custom.boss_damage_pct));
  if (m.set_by > kMaxPlayers || automatic > 1 || preset >= kDifficultyPresets ||
      !valid_difficulty(m.values) || !valid_difficulty(m.custom)) {
    return Error::bad_value;
  }
  m.auto_scale = automatic == 1;
  m.preset = static_cast<DifficultyPreset>(preset);
  return Error::none;
}

// PVP_HIT: u8 player, u8 victim (1 to 4, not the player), u8 cause, s32
// amount (1 to 80), 3 x f32 at, 3 x f32 from (finite).
Error encode_body(const PvpHit& m, Writer& w) {
  if (!valid_player_or_self(m.player_number) || !valid_player(m.victim) ||
      m.victim == m.player_number || m.amount < 1 || m.amount > kMaxPvpLife ||
      !all_finite(m.at) || !all_finite(m.from)) {
    return Error::bad_value;
  }
  w.u8(m.player_number);
  w.u8(m.victim);
  w.u8(m.cause);
  w.u32(static_cast<std::uint32_t>(m.amount));
  for (float f : m.at) w.f32(f);
  for (float f : m.from) w.f32(f);
  return Error::none;
}

Error decode_body(Reader& r, PvpHit& m) {
  m = PvpHit{};
  std::uint32_t amount = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.victim));
  COOP_READ(r.u8(m.cause));
  COOP_READ(r.u32(amount));
  for (float& f : m.at) COOP_READ(r.f32(f));
  for (float& f : m.from) COOP_READ(r.f32(f));
  if (!valid_player_or_self(m.player_number) || !valid_player(m.victim) ||
      m.victim == m.player_number || amount < 1 ||
      amount > static_cast<std::uint32_t>(kMaxPvpLife) || !all_finite(m.at) ||
      !all_finite(m.from)) {
    return Error::bad_value;
  }
  m.amount = static_cast<std::int32_t>(amount);
  return Error::none;
}

// PVP_HURT: u8 player, u8 attacker (1 to 4, not the player), s32 amount,
// s32 life (both 0 to 80), u8 flags (bits 0 and 1 only).
Error encode_body(const PvpHurt& m, Writer& w) {
  if (!valid_player_or_self(m.player_number) || !valid_player(m.attacker) ||
      m.attacker == m.player_number || m.amount < 0 || m.amount > kMaxPvpLife ||
      m.life < 0 || m.life > kMaxPvpLife || (m.flags & ~pvp_hurt::known) != 0) {
    return Error::bad_value;
  }
  w.u8(m.player_number);
  w.u8(m.attacker);
  w.u32(static_cast<std::uint32_t>(m.amount));
  w.u32(static_cast<std::uint32_t>(m.life));
  w.u8(m.flags);
  return Error::none;
}

Error decode_body(Reader& r, PvpHurt& m) {
  m = PvpHurt{};
  std::uint32_t amount = 0;
  std::uint32_t life = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.attacker));
  COOP_READ(r.u32(amount));
  COOP_READ(r.u32(life));
  COOP_READ(r.u8(m.flags));
  constexpr auto kMax = static_cast<std::uint32_t>(kMaxPvpLife);
  if (!valid_player_or_self(m.player_number) || !valid_player(m.attacker) ||
      m.attacker == m.player_number || amount > kMax || life > kMax ||
      (m.flags & ~pvp_hurt::known) != 0) {
    return Error::bad_value;
  }
  m.amount = static_cast<std::int32_t>(amount);
  m.life = static_cast<std::int32_t>(life);
  return Error::none;
}

// DBNO_MODE: u8 set by (0 server, 1 to 16), u8 mode (0 off, 1 on), u8 bleed-out
// seconds, u8 revive tenths of a second, u8 revive life (quarter hearts), u8 boss grow percent (protocol 26).
Error check_dbno_mode(const DbnoMode& m) {
  if (m.set_by > kMaxPlayers || m.bleed_s < kDbnoMinBleedS || m.bleed_s > kDbnoMaxBleedS ||
      m.revive_tenths < kDbnoMinReviveTenths || m.revive_tenths > kDbnoMaxReviveTenths ||
      m.revive_life < kDbnoMinReviveLife || m.revive_life > kDbnoMaxReviveLife || m.boss_grow > kDbnoMaxBossGrow) {
    return Error::bad_value;
  }
  return Error::none;
}

Error encode_body(const DbnoMode& m, Writer& w) {
  COOP_TRY(check_dbno_mode(m));
  w.u8(m.set_by);
  w.u8(m.on ? 1 : 0);
  w.u8(m.bleed_s);
  w.u8(m.revive_tenths);
  w.u8(m.revive_life);
  w.u8(m.boss_grow);
  return Error::none;
}

Error decode_body(Reader& r, DbnoMode& m) {
  m = DbnoMode{};
  std::uint8_t mode = 0;
  COOP_READ(r.u8(m.set_by));
  COOP_READ(r.u8(mode));
  COOP_READ(r.u8(m.bleed_s));
  COOP_READ(r.u8(m.revive_tenths));
  COOP_READ(r.u8(m.revive_life));
  COOP_READ(r.u8(m.boss_grow));
  if (mode > 1) return Error::bad_value;
  m.on = mode == 1;
  return check_dbno_mode(m);
}

// DBNO_STATE: u8 player, u8 state (0 up, 1 downed, 2 out, 3 spectating), u16 bleed-out
// tenths left, u8 reviver (0 nobody; not the player), u8 progress, u8 hold tenths (protocol 26). Only a
// downed player has time left and a hold (5 to 100), and only one with a reviver has progress.
Error check_dbno_status(const DbnoStatus& m) {
  if (!valid_player_or_self(m.player_number) || m.state > DbnoState::spectating ||
      m.left_tenths > kDbnoMaxLeftTenths || m.reviver > kMaxPlayers) {
    return Error::bad_value;
  }
  if (m.state != DbnoState::downed && (m.left_tenths != 0 || m.reviver != 0 || m.hold_tenths != 0)) return Error::bad_value;
  if (m.state == DbnoState::downed &&
      (m.hold_tenths < kDbnoMinReviveTenths || m.hold_tenths > kDbnoMaxReviveTenths)) {
    return Error::bad_value;
  }
  if (m.reviver == 0 && m.progress != 0) return Error::bad_value;
  if (m.reviver != 0 && m.reviver == m.player_number) return Error::bad_value;
  return Error::none;
}

Error encode_body(const DbnoStatus& m, Writer& w) {
  COOP_TRY(check_dbno_status(m));
  w.u8(m.player_number);
  w.u8(static_cast<std::uint8_t>(m.state));
  w.u16(m.left_tenths);
  w.u8(m.reviver);
  w.u8(m.progress);
  w.u8(m.hold_tenths);
  return Error::none;
}

Error decode_body(Reader& r, DbnoStatus& m) {
  m = DbnoStatus{};
  std::uint8_t state = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(state));
  COOP_READ(r.u16(m.left_tenths));
  COOP_READ(r.u8(m.reviver));
  COOP_READ(r.u8(m.progress));
  COOP_READ(r.u8(m.hold_tenths));
  if (state > static_cast<std::uint8_t>(DbnoState::spectating)) return Error::bad_value;
  m.state = static_cast<DbnoState>(state);
  return check_dbno_status(m);
}

// DBNO_REVIVE: u8 player, u8 target (1 to 16, not the player), u8 holding (0, 1).
Error encode_body(const DbnoRevive& m, Writer& w) {
  if (!valid_player_or_self(m.player_number) || !valid_player(m.target) ||
      m.target == m.player_number) {
    return Error::bad_value;
  }
  w.u8(m.player_number);
  w.u8(m.target);
  w.u8(m.holding ? 1 : 0);
  return Error::none;
}

Error decode_body(Reader& r, DbnoRevive& m) {
  m = DbnoRevive{};
  std::uint8_t holding = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(m.target));
  COOP_READ(r.u8(holding));
  if (!valid_player_or_self(m.player_number) || !valid_player(m.target) ||
      m.target == m.player_number || holding > 1) {
    return Error::bad_value;
  }
  m.holding = holding == 1;
  return Error::none;
}

// DBNO_THREAT: u8 player, u8 near (0 none, 1 an enemy near; others refused).
Error encode_body(const DbnoThreat& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  w.u8(m.player_number);
  w.u8(m.enemy_near ? 1 : 0);
  return Error::none;
}

Error decode_body(Reader& r, DbnoThreat& m) {
  m = DbnoThreat{};
  std::uint8_t value = 0;
  COOP_READ(r.u8(m.player_number));
  COOP_READ(r.u8(value));
  if (!valid_player_or_self(m.player_number) || value > 1) return Error::bad_value;
  m.enemy_near = value == 1;
  return Error::none;
}

// BOSS_ROOM: u8 player, scene, u8 room (0 to 15), u8 state (1 to 5).
Error encode_body(const BossRoom& m, Writer& w) {
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(check_string(m.scene, kMaxSceneChars));
  if (m.scene.empty() || m.room > kMaxBossRoom) return Error::bad_value;
  const auto state = static_cast<std::uint8_t>(m.state);
  if (state < 1 || state > 5) return Error::bad_value;
  w.u8(m.player_number);
  w.str(m.scene);
  w.u8(m.room);
  w.u8(state);
  return Error::none;
}

Error decode_body(Reader& r, BossRoom& m) {
  m = BossRoom{};
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(r.str(m.scene, kMaxSceneChars));
  std::uint8_t state = 0;
  COOP_READ(r.u8(m.room));
  COOP_READ(r.u8(state));
  if (m.scene.empty() || m.room > kMaxBossRoom || state < 1 || state > 5) return Error::bad_value;
  m.state = static_cast<BossState>(state);
  return Error::none;
}

Error read_pose_bones(Reader& r, std::vector<PoseBone>& bones, std::size_t below) {
  std::uint16_t count = 0;
  COOP_READ(r.u16(count));
  if (count > kMaxPoseBones) return Error::bad_value;
  if (r.left() < std::size_t{count} * 4) return Error::truncated;
  bones.resize(count);
  for (std::size_t i = 0; i < bones.size(); ++i) {
    PoseBone& b = bones[i];
    std::uint8_t parts = 0;
    COOP_READ(r.u16(b.bone));
    COOP_READ(r.u8(parts));
    COOP_READ(r.u8(b.flags));
    if (b.bone >= below || (i > 0 && b.bone <= bones[i - 1].bone)) {
      return Error::bad_value;
    }
    if ((parts & ~(pose_part::rotation | pose_part::translation | pose_part::scale)) != 0) {
      return Error::bad_value;
    }
    if (parts & pose_part::rotation) {
      COOP_READ(r.u32(b.rotation.emplace()));
      if (!valid_pose_rotation(*b.rotation)) return Error::bad_value;
    }
    if (parts & pose_part::translation) COOP_TRY(read_s16s(r, b.translation.emplace()));
    if (parts & pose_part::scale) COOP_TRY(read_s16s(r, b.scale.emplace()));
  }
  return Error::none;
}

Error decode_body(Reader& r, PlayerPose& m) {
  m = PlayerPose{};
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_READ(r.u64(m.time.server_time_us));
  COOP_READ(r.u32(m.time.sequence));
  COOP_READ(r.u32(m.skeleton));
  return read_pose_bones(r, m.bones, kMaxPoseBones);
}

Error decode_body(Reader& r, ObjectPose& m) {
  m = ObjectPose{};
  COOP_READ(r.u8(m.player_number));
  if (!valid_player_or_self(m.player_number)) return Error::bad_value;
  COOP_TRY(read_object_id(r, m.id));
  COOP_READ(r.u16(m.epoch));
  COOP_READ(r.u64(m.time.server_time_us));
  COOP_READ(r.u32(m.time.sequence));
  COOP_READ(r.u32(m.skeleton));
  COOP_READ(r.u16(m.total));
  if (m.total == 0 || m.total > kMaxPoseBones) return Error::bad_value;
  return read_pose_bones(r, m.bones, m.total);
}

template <typename T>
Error decode_as(Reader& body, Message& out) {
  T value{};
  COOP_TRY(decode_body(body, value));
  if (body.left() != 0) return Error::trailing_bytes;
  out = std::move(value);
  return Error::none;
}

#undef COOP_READ
#undef COOP_TRY

}  // namespace

std::string_view to_string(Error error) {
  switch (error) {
    case Error::none: return "none";
    case Error::truncated: return "truncated";
    case Error::trailing_bytes: return "trailing bytes";
    case Error::bad_length: return "bad length";
    case Error::string_too_long: return "string too long";
    case Error::bad_utf8: return "bad UTF-8";
    case Error::bad_value: return "bad value";
    case Error::missing_component: return "missing component";
    case Error::duplicate_component: return "duplicate component";
    case Error::unknown_type: return "unknown message type";
    case Error::too_large: return "too large";
    case Error::wrong_channel: return "wrong channel";
    case Error::wrong_sender: return "wrong sender";
  }
  return "unknown error";
}

std::uint16_t save_part_count(std::uint32_t total_size) {
  if (total_size == 0 || total_size > kMaxSaveBytes) return 0;
  return static_cast<std::uint16_t>((total_size + kMaxSavePart - 1) / kMaxSavePart);
}

std::size_t save_part_size(std::uint32_t total_size, std::uint16_t index) {
  const std::uint16_t count = save_part_count(total_size);
  if (index >= count) return 0;
  if (index + 1 < count) return kMaxSavePart;
  return total_size - static_cast<std::size_t>(index) * kMaxSavePart;
}

MessageType type_of(const Message& message) {
  static constexpr MessageType kTypes[] = {  // in the order of Message's alternatives
      MessageType::hello,         MessageType::welcome,     MessageType::refused,
      MessageType::player_joined, MessageType::player_left, MessageType::ping,
      MessageType::pong,          MessageType::player_status, MessageType::chat,
      MessageType::player_sample, MessageType::test_payload,
      MessageType::join_partner,  MessageType::flag_set,    MessageType::flag_state,
      MessageType::flag_snapshot, MessageType::host, MessageType::player_equip,
      MessageType::object_present, MessageType::object_owner, MessageType::handover_ask,
      MessageType::handover_state, MessageType::object_spawn, MessageType::object_sample,
      MessageType::object_remove, MessageType::damage, MessageType::player_pose,
      MessageType::time_of_day, MessageType::grass_cut, MessageType::object_group,
      MessageType::world_break,
      MessageType::world_move, MessageType::world_place, MessageType::world_hit,
      MessageType::drop_spawn, MessageType::drop_take, MessageType::drop_ask,
      MessageType::boss_room, MessageType::sign_cut, MessageType::flag_reset,
      MessageType::flag_origin, MessageType::join_challenge, MessageType::join_proof,
      MessageType::save_ask,    MessageType::save_part,   MessageType::player_life,
      MessageType::pvp_mode,    MessageType::pvp_hit,   MessageType::pvp_hurt,
      MessageType::fish_lure,   MessageType::rejoin_token, MessageType::rejoin_claim,
      MessageType::dungeon_event,
      MessageType::door_play,
      MessageType::player_ride,
      MessageType::ocarina_note,
      MessageType::platform_clock,
      MessageType::platform_counter,
      MessageType::dbno_mode,   MessageType::dbno_state, MessageType::dbno_revive,
      MessageType::dbno_threat,
      MessageType::difficulty,
      MessageType::boss_difficulty, MessageType::scene_enemies,
      MessageType::voice_frame,
      MessageType::mod_list,      MessageType::mod_settings, MessageType::mod_data,
      MessageType::lobby_action,  MessageType::lobby_mutes, MessageType::lobby_result,
      MessageType::local_join,
      MessageType::local_joined,
      MessageType::local_leave,
      MessageType::local_sample,
      MessageType::local_message,
      MessageType::link_sound,
      MessageType::link_effect,
      MessageType::boss_scene,  MessageType::boss_heart,
      MessageType::player_look,
      MessageType::switch_state,
      MessageType::join_knock,  MessageType::join_allow,
      MessageType::host_id,     MessageType::player_id,
      MessageType::bomb_take,   MessageType::bomb_answer, MessageType::bomb_share,
      MessageType::lift_ask,    MessageType::lift_answer, MessageType::lift_place,
      MessageType::lift_share,
      MessageType::pvp_strike,  MessageType::pvp_result,  MessageType::pvp_native,
      MessageType::boss_alive,
      MessageType::emote,
      MessageType::party_wait_mode,
      MessageType::navi_sample, MessageType::navi_state,
      MessageType::player_input,
      MessageType::player_form, MessageType::form_moves, MessageType::kill_credit,
      MessageType::horse_hit,
      MessageType::player_name,
      MessageType::ocarina_sound,
      MessageType::side_pick,   MessageType::side_state,  MessageType::possess_ask,
      MessageType::possess_state, MessageType::round_state, MessageType::side_set,
      MessageType::hv_score,
      MessageType::ocarina_bend,
      MessageType::story_end, MessageType::story_runs, MessageType::whisper,
      MessageType::flag_digest, MessageType::flag_digest_ask,
      MessageType::pickup_share, MessageType::flag_load,
      MessageType::flag_delta, MessageType::flag_delta_ack,
      MessageType::hv_ready, MessageType::hv_preflight, MessageType::hv_setup,
      MessageType::grab_state, MessageType::event_ring,
      MessageType::enemy_sound,
      MessageType::peer_offer, MessageType::peer_link, MessageType::peer_end,
      MessageType::steam_here, MessageType::steam_path, MessageType::mirror_body,
      MessageType::lobby_bans, MessageType::lobby_ban_edit,
      MessageType::malice_state, MessageType::raise_ask,
      MessageType::save_offer, MessageType::save_offer_answer, MessageType::kill_owed,
      MessageType::report_offer,
      MessageType::rogue_wave, MessageType::object_pose,
  };
  static_assert(std::size(kTypes) == std::variant_size_v<Message>);
  return kTypes[message.index()];
}

std::uint8_t channel_of(const Message& message) { return channel_of(type_of(message)); }

std::string type_name(std::uint16_t type) {
  switch (static_cast<MessageType>(type)) {
    case MessageType::hello: return "HELLO";
    case MessageType::welcome: return "WELCOME";
    case MessageType::refused: return "REFUSED";
    case MessageType::player_joined: return "PLAYER_JOINED";
    case MessageType::player_left: return "PLAYER_LEFT";
    case MessageType::ping: return "PING";
    case MessageType::pong: return "PONG";
    case MessageType::player_status: return "PLAYER_STATUS";
    case MessageType::chat: return "CHAT";
    case MessageType::player_sample: return "PLAYER_SAMPLE";
    case MessageType::test_payload: return "TEST_PAYLOAD";
    case MessageType::join_partner: return "JOIN_PARTNER";
    case MessageType::flag_set: return "FLAG_SET";
    case MessageType::flag_state: return "FLAG_STATE";
    case MessageType::flag_snapshot: return "FLAG_SNAPSHOT";
    case MessageType::host: return "HOST";
    case MessageType::player_equip: return "PLAYER_EQUIP";
    case MessageType::object_present: return "OBJECT_PRESENT";
    case MessageType::object_owner: return "OBJECT_OWNER";
    case MessageType::handover_ask: return "HANDOVER_ASK";
    case MessageType::handover_state: return "HANDOVER_STATE";
    case MessageType::object_spawn: return "OBJECT_SPAWN";
    case MessageType::object_sample: return "OBJECT_SAMPLE";
    case MessageType::object_pose: return "OBJECT_POSE";
    case MessageType::object_remove: return "OBJECT_REMOVE";
    case MessageType::damage: return "DAMAGE";
    case MessageType::player_pose: return "PLAYER_POSE";
    case MessageType::time_of_day: return "TIME_OF_DAY";
    case MessageType::grass_cut: return "GRASS_CUT";
    case MessageType::object_group: return "OBJECT_GROUP";
    case MessageType::world_break: return "WORLD_BREAK";
    case MessageType::world_move: return "WORLD_MOVE";
    case MessageType::world_place: return "WORLD_PLACE";
    case MessageType::world_hit: return "WORLD_HIT";
    case MessageType::drop_spawn: return "DROP_SPAWN";
    case MessageType::drop_take: return "DROP_TAKE";
    case MessageType::drop_ask: return "DROP_ASK";
    case MessageType::boss_room: return "BOSS_ROOM";
    case MessageType::sign_cut: return "SIGN_CUT";
    case MessageType::flag_reset: return "FLAG_RESET";
    case MessageType::flag_load: return "FLAG_LOAD";
    case MessageType::flag_delta: return "FLAG_DELTA";
    case MessageType::flag_delta_ack: return "FLAG_DELTA_ACK";
    case MessageType::ocarina_note: return "OCARINA_NOTE";
    case MessageType::ocarina_sound: return "OCARINA_SOUND";
    case MessageType::ocarina_bend: return "OCARINA_BEND";
    case MessageType::flag_origin: return "FLAG_ORIGIN";
    case MessageType::join_challenge: return "JOIN_CHALLENGE";
    case MessageType::join_proof: return "JOIN_PROOF";
    case MessageType::save_ask: return "SAVE_ASK";
    case MessageType::save_part: return "SAVE_PART";
    case MessageType::save_offer: return "SAVE_OFFER";
    case MessageType::save_offer_answer: return "SAVE_OFFER_ANSWER";
    case MessageType::pvp_mode: return "PVP_MODE";
    case MessageType::pvp_hit: return "PVP_HIT";
    case MessageType::pvp_hurt: return "PVP_HURT";
    case MessageType::player_life: return "PLAYER_LIFE";
    case MessageType::fish_lure: return "FISH_LURE";
    case MessageType::rejoin_token: return "REJOIN_TOKEN";
    case MessageType::rejoin_claim: return "REJOIN_CLAIM";
    case MessageType::switch_state: return "SWITCH_STATE";
    case MessageType::dungeon_event: return "DUNGEON_EVENT";
    case MessageType::player_ride: return "PLAYER_RIDE";
    case MessageType::platform_clock: return "PLATFORM_CLOCK";
    case MessageType::platform_counter: return "PLATFORM_COUNTER";
    case MessageType::door_play: return "DOOR_PLAY";
    case MessageType::dbno_mode: return "DBNO_MODE";
    case MessageType::dbno_state: return "DBNO_STATE";
    case MessageType::dbno_revive: return "DBNO_REVIVE";
    case MessageType::dbno_threat: return "DBNO_THREAT";
    case MessageType::difficulty: return "DIFFICULTY";
    case MessageType::boss_difficulty: return "BOSS_DIFFICULTY";
    case MessageType::scene_enemies: return "SCENE_ENEMIES";
    case MessageType::voice_frame: return "VOICE_FRAME";
    case MessageType::mod_list: return "MOD_LIST";
    case MessageType::mod_settings: return "MOD_SETTINGS";
    case MessageType::mod_data: return "MOD_DATA";
    case MessageType::lobby_action: return "LOBBY_ACTION";
    case MessageType::lobby_mutes: return "LOBBY_MUTES";
    case MessageType::lobby_result: return "LOBBY_RESULT";
    case MessageType::lobby_bans: return "LOBBY_BANS";
    case MessageType::lobby_ban_edit: return "LOBBY_BAN_EDIT";
    case MessageType::local_join: return "LOCAL_JOIN";
    case MessageType::local_joined: return "LOCAL_JOINED";
    case MessageType::local_leave: return "LOCAL_LEAVE";
    case MessageType::local_sample: return "LOCAL_SAMPLE";
    case MessageType::local_message: return "LOCAL_MESSAGE";
    case MessageType::player_look: return "PLAYER_LOOK";
    case MessageType::link_sound: return "LINK_SOUND";
    case MessageType::link_effect: return "LINK_EFFECT";
    case MessageType::enemy_sound: return "ENEMY_SOUND";
    case MessageType::rogue_wave: return "ROGUE_WAVE";
    case MessageType::boss_scene: return "BOSS_SCENE";
    case MessageType::boss_heart: return "BOSS_HEART";
    case MessageType::boss_alive: return "BOSS_ALIVE";
    case MessageType::join_knock: return "JOIN_KNOCK";
    case MessageType::join_allow: return "JOIN_ALLOW";
    case MessageType::host_id: return "HOST_ID";
    case MessageType::player_id: return "PLAYER_ID";
    case MessageType::bomb_take: return "BOMB_TAKE";
    case MessageType::bomb_answer: return "BOMB_ANSWER";
    case MessageType::bomb_share: return "BOMB_SHARE";
    case MessageType::lift_ask: return "LIFT_ASK";
    case MessageType::lift_answer: return "LIFT_ANSWER";
    case MessageType::lift_place: return "LIFT_PLACE";
    case MessageType::lift_share: return "LIFT_SHARE";
    case MessageType::pvp_strike: return "PVP_STRIKE";
    case MessageType::pvp_result: return "PVP_RESULT";
    case MessageType::pvp_native: return "PVP_NATIVE";
    case MessageType::navi_sample: return "NAVI_SAMPLE";
    case MessageType::navi_state: return "NAVI_STATE";
    case MessageType::mirror_body: return "MIRROR_BODY";
    case MessageType::player_input: return "PLAYER_INPUT";
    case MessageType::party_wait_mode: return "PARTY_WAIT_MODE";
    case MessageType::player_form: return "PLAYER_FORM";
    case MessageType::form_moves: return "FORM_MOVES";
    case MessageType::kill_credit: return "KILL_CREDIT";
    case MessageType::kill_owed: return "KILL_OWED";
    case MessageType::grab_state: return "GRAB_STATE";
    case MessageType::horse_hit: return "HORSE_HIT";
    case MessageType::side_pick: return "SIDE_PICK";
    case MessageType::side_state: return "SIDE_STATE";
    case MessageType::possess_ask: return "POSSESS_ASK";
    case MessageType::possess_state: return "POSSESS_STATE";
    case MessageType::round_state: return "ROUND_STATE";
    case MessageType::side_set: return "SIDE_SET";
    case MessageType::hv_score: return "HV_SCORE";
    case MessageType::hv_ready: return "HV_READY";
    case MessageType::hv_preflight: return "HV_PREFLIGHT";
    case MessageType::hv_setup: return "HV_SETUP";
    case MessageType::malice_state: return "MALICE_STATE";
    case MessageType::raise_ask: return "RAISE_ASK";
    case MessageType::emote: return "EMOTE";
    case MessageType::flag_digest: return "FLAG_DIGEST";
    case MessageType::flag_digest_ask: return "FLAG_DIGEST_ASK";
    case MessageType::player_name: return "PLAYER_NAME";
    case MessageType::story_end: return "STORY_END";
    case MessageType::story_runs: return "STORY_RUNS";
    case MessageType::whisper: return "WHISPER";
    case MessageType::report_offer: return "REPORT_OFFER";
    case MessageType::event_ring: return "EVENT_RING";
    case MessageType::peer_offer: return "PEER_OFFER";
    case MessageType::peer_link: return "PEER_LINK";
    case MessageType::peer_end: return "PEER_END";
    case MessageType::steam_here: return "STEAM_HERE";
    case MessageType::steam_path: return "STEAM_PATH";
    case MessageType::pickup_share: return "PICKUP_SHARE";
  }
  return "type " + std::to_string(type);
}

std::optional<RingLane> ring_lane_of(MessageType type) {
  switch (type) {
    case MessageType::link_sound:
    case MessageType::link_effect:
    case MessageType::enemy_sound:
    case MessageType::emote:
      return RingLane::sounds;
    case MessageType::world_break:
    case MessageType::world_place:
    case MessageType::world_hit:
    case MessageType::sign_cut:
    case MessageType::grass_cut:
    case MessageType::door_play:
    case MessageType::dungeon_event:
    case MessageType::switch_state:
      return RingLane::world;
    default:
      return std::nullopt;
  }
}

std::uint8_t channel_of(MessageType type) {
  switch (type) {
    case MessageType::player_sample:
    case MessageType::player_pose:
    case MessageType::player_ride:
    case MessageType::navi_sample:
    case MessageType::navi_state:
    case MessageType::mirror_body:
    case MessageType::player_input:
    case MessageType::form_moves:
    case MessageType::test_payload:
    case MessageType::local_sample:
    case MessageType::lift_place:
      return kChannelPlayerSamples;
    case MessageType::flag_set:
    case MessageType::flag_state:
    case MessageType::flag_reset:
    case MessageType::flag_load:
    case MessageType::flag_delta:
    case MessageType::flag_delta_ack:
    case MessageType::flag_origin:
    case MessageType::flag_snapshot:
    case MessageType::host:
    case MessageType::boss_alive:
    case MessageType::flag_digest:
    case MessageType::flag_digest_ask:
      return kChannelProgress;
    case MessageType::object_sample:
    case MessageType::object_pose:
    case MessageType::world_move:
    case MessageType::platform_clock:
    case MessageType::platform_counter:
      return kChannelObjectSamples;
    case MessageType::voice_frame:
      return kChannelVoice;
    case MessageType::object_present:
    case MessageType::object_owner:
    case MessageType::handover_ask:
    case MessageType::handover_state:
    case MessageType::object_spawn:
    case MessageType::object_remove:
    case MessageType::damage:
    case MessageType::object_group:
    case MessageType::fish_lure:
    case MessageType::drop_spawn:
    case MessageType::drop_take:
    case MessageType::drop_ask:
    case MessageType::pvp_hit:
    case MessageType::pvp_hurt:
    case MessageType::dbno_revive:
    case MessageType::bomb_take:
    case MessageType::bomb_answer:
    case MessageType::bomb_share:
    case MessageType::lift_ask:
    case MessageType::lift_answer:
    case MessageType::lift_share:
    case MessageType::pvp_strike:
    case MessageType::pvp_result:
    case MessageType::pvp_native:
    case MessageType::horse_hit:
      return kChannelOwnership;
    default:
      return kChannelSession;
  }
}

bool allowed_on_channel(MessageType type, std::uint8_t channel) {
  switch (type) {
    case MessageType::hello:
    case MessageType::join_challenge:
    case MessageType::join_proof:
    case MessageType::host_id:
    case MessageType::player_id:
    case MessageType::rejoin_token:
    case MessageType::rejoin_claim:
    case MessageType::welcome:
    case MessageType::refused:
    case MessageType::player_joined:
    case MessageType::player_name:
    case MessageType::player_left:
    case MessageType::ping:
    case MessageType::pong:
    case MessageType::player_status:
    case MessageType::player_life:
    case MessageType::chat:
    case MessageType::whisper:
    case MessageType::report_offer:
    case MessageType::event_ring:
    case MessageType::peer_offer:
    case MessageType::peer_link:
    case MessageType::peer_end:
    case MessageType::steam_here:
    case MessageType::steam_path:
    case MessageType::pickup_share:
    case MessageType::join_partner:
    case MessageType::player_equip:
    case MessageType::time_of_day:
    case MessageType::grass_cut:
    case MessageType::world_break:
    case MessageType::world_place:
    case MessageType::world_hit:
    case MessageType::boss_room:
    case MessageType::sign_cut:
    case MessageType::switch_state:
    case MessageType::dungeon_event:
    case MessageType::door_play:
    case MessageType::story_end:
    case MessageType::story_runs:
    case MessageType::save_ask:
    case MessageType::save_part:
    case MessageType::save_offer:
    case MessageType::save_offer_answer:
    case MessageType::pvp_mode:
    case MessageType::party_wait_mode:
    case MessageType::difficulty:
    case MessageType::boss_difficulty:
    case MessageType::scene_enemies:
    case MessageType::mod_list:
    case MessageType::mod_settings:
    case MessageType::mod_data:
    case MessageType::lobby_action:
    case MessageType::lobby_mutes:
    case MessageType::lobby_result:
    case MessageType::lobby_bans:
    case MessageType::lobby_ban_edit:
    case MessageType::ocarina_note:
    case MessageType::ocarina_sound:
    case MessageType::ocarina_bend:
    case MessageType::dbno_mode:
    case MessageType::dbno_state:
    case MessageType::dbno_threat:
    case MessageType::local_join:
    case MessageType::local_joined:
    case MessageType::local_leave:
    case MessageType::local_message:
    case MessageType::player_look:
    case MessageType::link_sound:
    case MessageType::link_effect:
    case MessageType::enemy_sound:
    case MessageType::rogue_wave:
    case MessageType::emote:
    case MessageType::player_form:
    case MessageType::kill_credit:
    case MessageType::kill_owed:
    case MessageType::grab_state:
    case MessageType::boss_scene:
    case MessageType::boss_heart:
    case MessageType::join_knock:
    case MessageType::join_allow:
    case MessageType::side_pick:
    case MessageType::side_state:
    case MessageType::possess_ask:
    case MessageType::possess_state:
    case MessageType::round_state:
    case MessageType::side_set:
    case MessageType::hv_score:
    case MessageType::hv_ready:
    case MessageType::hv_preflight:
    case MessageType::hv_setup:
    case MessageType::malice_state:
    case MessageType::raise_ask:
      return channel == kChannelSession;
    case MessageType::flag_set:
    case MessageType::flag_state:
    case MessageType::flag_reset:
    case MessageType::flag_load:
    case MessageType::flag_delta:
    case MessageType::flag_delta_ack:
    case MessageType::flag_origin:
    case MessageType::flag_snapshot:
    case MessageType::host:
    case MessageType::boss_alive:
    case MessageType::flag_digest:
    case MessageType::flag_digest_ask:
      return channel == kChannelProgress;
    case MessageType::player_sample:
    case MessageType::player_pose:
    case MessageType::player_ride:
    case MessageType::navi_sample:
    case MessageType::navi_state:
    case MessageType::player_input:
    case MessageType::form_moves:
    case MessageType::local_sample:
    case MessageType::lift_place:
      return channel == kChannelPlayerSamples;
    case MessageType::object_sample:
    case MessageType::object_pose:
    case MessageType::world_move:
    case MessageType::platform_clock:
    case MessageType::platform_counter:
      return channel == kChannelObjectSamples;
    case MessageType::voice_frame:
      return channel == kChannelVoice;
    case MessageType::object_present:
    case MessageType::object_owner:
    case MessageType::handover_ask:
    case MessageType::handover_state:
    case MessageType::object_spawn:
    case MessageType::object_remove:
    case MessageType::damage:
    case MessageType::object_group:
    case MessageType::fish_lure:
    case MessageType::drop_spawn:
    case MessageType::drop_take:
    case MessageType::drop_ask:
    case MessageType::pvp_hit:
    case MessageType::pvp_hurt:
    case MessageType::dbno_revive:
    case MessageType::bomb_take:
    case MessageType::bomb_answer:
    case MessageType::bomb_share:
    case MessageType::lift_ask:
    case MessageType::lift_answer:
    case MessageType::lift_share:
    case MessageType::pvp_strike:
    case MessageType::pvp_result:
    case MessageType::pvp_native:
    case MessageType::horse_hit:
      return channel == kChannelOwnership;
    case MessageType::mirror_body:  // (on: samples; off: session, reliable)
    case MessageType::test_payload:
      return channel == kChannelSession || channel == kChannelPlayerSamples;
  }
  return false;
}

bool may_send(Sender from, MessageType type) {
  switch (type) {
    case MessageType::hello:
    case MessageType::peer_link:
    case MessageType::steam_here:
    case MessageType::join_proof:
    case MessageType::player_id:
    case MessageType::rejoin_claim:
    case MessageType::object_group:
    case MessageType::fish_lure:
    case MessageType::lobby_action:
    case MessageType::lobby_ban_edit:
    case MessageType::local_join:
    case MessageType::local_leave:
    case MessageType::local_sample:
    case MessageType::local_message:
    case MessageType::join_allow:
    case MessageType::bomb_take:
    case MessageType::bomb_share:
    case MessageType::lift_share:
    case MessageType::side_pick:
    case MessageType::side_set:
    case MessageType::possess_ask:
    case MessageType::raise_ask:
    case MessageType::hv_ready:
      return from == Sender::client;
    case MessageType::welcome:
    case MessageType::refused:
    case MessageType::join_challenge:
    case MessageType::host_id:
    case MessageType::rejoin_token:
    case MessageType::player_joined:
    case MessageType::player_left:
    case MessageType::host:
    case MessageType::object_owner:
    case MessageType::handover_ask:
    case MessageType::flag_origin:
    case MessageType::lobby_mutes:
    case MessageType::lobby_result:
    case MessageType::lobby_bans:
    case MessageType::local_joined:
    case MessageType::join_knock:
    case MessageType::bomb_answer:
    case MessageType::side_state:
    case MessageType::hv_score:
    case MessageType::hv_preflight:
    case MessageType::malice_state:
    case MessageType::scene_enemies:
    case MessageType::peer_offer:
    case MessageType::peer_end:
    case MessageType::steam_path:
      return from == Sender::server;
    case MessageType::ping:
    case MessageType::pong:
    case MessageType::player_status:
    case MessageType::player_life:
    case MessageType::chat:
    case MessageType::whisper:
    case MessageType::report_offer:
    case MessageType::event_ring:
    case MessageType::hv_setup:
    case MessageType::pickup_share:
    case MessageType::player_sample:
    case MessageType::player_pose:
    case MessageType::player_ride:
    case MessageType::navi_sample:
    case MessageType::navi_state:
    case MessageType::mirror_body:
    case MessageType::player_input:
    case MessageType::test_payload:
    case MessageType::join_partner:
    case MessageType::flag_set:
    case MessageType::flag_state:
    case MessageType::flag_reset:
    case MessageType::flag_load:
    case MessageType::flag_delta:
    case MessageType::flag_delta_ack:
    case MessageType::flag_snapshot:
    case MessageType::flag_digest:
    case MessageType::flag_digest_ask:
    case MessageType::player_equip:
    case MessageType::object_present:
    case MessageType::handover_state:
    case MessageType::object_spawn:
    case MessageType::object_sample:
    case MessageType::object_pose:
    case MessageType::object_remove:
    case MessageType::damage:
    case MessageType::time_of_day:
    case MessageType::grass_cut:
    case MessageType::world_break:
    case MessageType::world_move:
    case MessageType::platform_clock:
    case MessageType::platform_counter:
    case MessageType::voice_frame:
    case MessageType::world_place:
    case MessageType::world_hit:
    case MessageType::drop_spawn:
    case MessageType::drop_take:
    case MessageType::drop_ask:
    case MessageType::boss_room:
    case MessageType::sign_cut:
    case MessageType::switch_state:
    case MessageType::dungeon_event:
    case MessageType::door_play:
    case MessageType::story_end:
    case MessageType::story_runs:
    case MessageType::save_ask:
    case MessageType::save_part:
    case MessageType::save_offer:
    case MessageType::save_offer_answer:
    case MessageType::pvp_mode:
    case MessageType::party_wait_mode:
    case MessageType::difficulty:
    case MessageType::boss_difficulty:
    case MessageType::mod_list:
    case MessageType::mod_settings:
    case MessageType::mod_data:
    case MessageType::pvp_hit:
    case MessageType::pvp_hurt:
    case MessageType::ocarina_note:
    case MessageType::ocarina_sound:
    case MessageType::ocarina_bend:
    case MessageType::dbno_mode:
    case MessageType::dbno_state:
    case MessageType::dbno_revive:
    case MessageType::dbno_threat:
    case MessageType::player_look:
    case MessageType::link_sound:
    case MessageType::link_effect:
    case MessageType::enemy_sound:
    case MessageType::rogue_wave:
    case MessageType::boss_scene:
    case MessageType::boss_heart:
    case MessageType::boss_alive:
    case MessageType::emote:
    case MessageType::lift_ask:
    case MessageType::lift_answer:
    case MessageType::lift_place:
    case MessageType::pvp_strike:
    case MessageType::pvp_result:
    case MessageType::pvp_native:
    case MessageType::player_form:
    case MessageType::form_moves:
    case MessageType::kill_credit:
    case MessageType::kill_owed:
    case MessageType::grab_state:
    case MessageType::horse_hit:
    case MessageType::possess_state:
    case MessageType::round_state:
    case MessageType::player_name:
      return true;
  }
  return false;
}

namespace {

// The player field of the relayed messages, or null.
template <typename M>
auto* player_field(M& message) {
  using Field = std::conditional_t<std::is_const_v<M>, const std::uint8_t, std::uint8_t>;
  Field* field = nullptr;
  std::visit(
      [&field](auto& m) {
        using T = std::remove_cvref_t<decltype(m)>;
        if constexpr (std::is_same_v<T, PlayerStatus> || std::is_same_v<T, Chat> ||
                      std::is_same_v<T, PlayerSample> || std::is_same_v<T, JoinPartner> ||
                      std::is_same_v<T, FlagSet> || std::is_same_v<T, FlagState> ||
                      std::is_same_v<T, FlagReset> || std::is_same_v<T, FlagOrigin> ||
                      std::is_same_v<T, FlagDelta> ||
                      std::is_same_v<T, PlayerEquip> || std::is_same_v<T, ObjectPresent> ||
                      std::is_same_v<T, HandoverState> || std::is_same_v<T, ObjectSpawn> ||
                      std::is_same_v<T, ObjectSample> || std::is_same_v<T, ObjectRemove> ||
                      std::is_same_v<T, ObjectPose> || std::is_same_v<T, Damage> || std::is_same_v<T, PlayerPose> ||
                      std::is_same_v<T, TimeOfDay> || std::is_same_v<T, GrassCut> ||
                      std::is_same_v<T, ObjectGroup> || std::is_same_v<T, FishLure> ||
                      std::is_same_v<T, WorldBreak> || std::is_same_v<T, WorldMove> ||
                      std::is_same_v<T, WorldPlace> || std::is_same_v<T, WorldHit> ||
                      std::is_same_v<T, DropSpawn> || std::is_same_v<T, DropTake> ||
                      std::is_same_v<T, DropAsk> || std::is_same_v<T, BossRoom> ||
                      std::is_same_v<T, SignCut> || std::is_same_v<T, SaveAsk> ||
                      std::is_same_v<T, SavePart> || std::is_same_v<T, PlayerLife> ||
                      std::is_same_v<T, PvpHit> || std::is_same_v<T, PvpHurt> ||
                      std::is_same_v<T, DungeonEvent> || std::is_same_v<T, SwitchState> || std::is_same_v<T, StoryEnd> ||
                      std::is_same_v<T, StoryRuns> ||
                      std::is_same_v<T, DoorPlay> ||
                      std::is_same_v<T, PlayerRide> || std::is_same_v<T, NaviSample> || std::is_same_v<T, NaviState> || std::is_same_v<T, MirrorBody> ||
                      std::is_same_v<T, PlayerInput> ||
                      std::is_same_v<T, OcarinaNote> || std::is_same_v<T, OcarinaSound> || std::is_same_v<T, OcarinaBend> ||
                      std::is_same_v<T, PlatformClock> ||
                      std::is_same_v<T, PlatformCounter> ||
                      std::is_same_v<T, DbnoStatus> || std::is_same_v<T, DbnoRevive> ||
                      std::is_same_v<T, DbnoThreat> ||
                      std::is_same_v<T, VoiceFrame> ||
                      std::is_same_v<T, ModList> || std::is_same_v<T, ModSettings> ||
                      std::is_same_v<T, ModData> ||
                      std::is_same_v<T, LinkSound> || std::is_same_v<T, LinkEffect> || std::is_same_v<T, EnemySound> ||
                      std::is_same_v<T, RogueWave> ||
                      std::is_same_v<T, BossScene> || std::is_same_v<T, BossHeart> ||
                      std::is_same_v<T, BossAlive> || std::is_same_v<T, Emote> || std::is_same_v<T, PlayerLook> || std::is_same_v<T, LiftAsk> ||
                      std::is_same_v<T, LiftAnswer> || std::is_same_v<T, LiftPlace> ||
                      std::is_same_v<T, PvpStrike> || std::is_same_v<T, PvpResult> ||
                      std::is_same_v<T, PvpNative> || std::is_same_v<T, PlayerForm> ||
                      std::is_same_v<T, FormMoves> || std::is_same_v<T, KillCredit> || std::is_same_v<T, GrabState> ||
                      std::is_same_v<T, KillOwed> ||
                      std::is_same_v<T, HorseHit> || std::is_same_v<T, PossessAsk> ||
                      std::is_same_v<T, PossessState> || std::is_same_v<T, PlayerName> ||
                      std::is_same_v<T, MaliceState> || std::is_same_v<T, RaiseAsk> ||
                      std::is_same_v<T, Whisper> || std::is_same_v<T, EventRing> || std::is_same_v<T, ReportOffer> ||
                      std::is_same_v<T, FlagDigest> || std::is_same_v<T, FlagDigestAsk> ||
                      std::is_same_v<T, PickupShare> || std::is_same_v<T, SaveOffer>) {
          field = &m.player_number;
        }
      },
      message);
  return field;
}

}  // namespace

Error check_received(const Message& message, Sender from, std::uint8_t channel) {
  const MessageType type = type_of(message);
  if (!may_send(from, type)) return Error::wrong_sender;
  if (!allowed_on_channel(type, channel)) return Error::wrong_channel;
  if (const std::uint8_t* player = player_field(message)) {
    // (fix-public-automod-0144: a CHAT from the server with player 0 is the server's own line: a vote, a kick; a game
    // before 0.15.0 drops it here)
    const bool ok = from == Sender::client ? *player == kPlayerSelf
                                           : valid_player(*player) ||
                                                 (*player == kPlayerSelf && std::holds_alternative<Chat>(message));
    if (!ok) return Error::wrong_sender;
  }
  return Error::none;
}

std::optional<std::uint8_t> sender_of(const Message& message) {
  if (const std::uint8_t* player = player_field(message)) return *player;
  return std::nullopt;
}

bool set_sender(Message& message, std::uint8_t player) {
  std::uint8_t* field = player_field(message);
  if (field == nullptr || !valid_player(player)) return false;
  // A player cannot ask to join itself or answer itself.
  if (const auto* j = std::get_if<JoinPartner>(&message); j && j->other_player == player) {
    return false;
  }
  // Nor hit itself or be hurt by itself (PvP).
  if (const auto* h = std::get_if<PvpHit>(&message); h && h->victim == player) return false;
  if (const auto* h = std::get_if<PvpHurt>(&message); h && h->attacker == player) return false;
  // Nor revive itself (down but not out).
  if (const auto* d = std::get_if<DbnoRevive>(&message); d && d->target == player) return false;
  // Nor lift itself (native puppets phase 3).
  if (const auto* l = std::get_if<LiftAsk>(&message); l && l->lifted == player) return false;
  if (const auto* l = std::get_if<LiftAnswer>(&message); l && l->lifter == player) return false;
  if (const auto* l = std::get_if<LiftPlace>(&message); l && l->lifted == player) return false;
  if (const auto* d = std::get_if<DbnoStatus>(&message); d && d->reviver == player) return false;
  // Nor strike itself (PvP on real bodies).
  if (const auto* s = std::get_if<PvpStrike>(&message); s && s->victim == player) return false;
  if (const auto* s = std::get_if<PvpResult>(&message); s && s->attacker == player) return false;
  // Nor hits its own horse here (its own game does).
  if (const auto* h = std::get_if<HorseHit>(&message); h && h->owner == player) return false;
  // Nor whisper to itself (WHISPER).
  if (const auto* w = std::get_if<Whisper>(&message); w && w->target == player) return false;
  // Nor kill the enemy it possessed (Heroes vs Villains: the killer is a Hero).
  if (const auto* p = std::get_if<PossessState>(&message); p && p->killer == player) return false;
  *field = player;
  return true;
}

Error encode(const Message& message, std::vector<std::uint8_t>& out) {
  const std::size_t start = out.size();
  Writer w(out);
  w.u16(static_cast<std::uint16_t>(type_of(message)));
  const std::size_t at = w.begin_length();
  Error e = std::visit([&w](const auto& m) { return encode_body(m, w); }, message);
  if (e == Error::none && !w.finish_length(at)) e = Error::too_large;
  if (e != Error::none) out.resize(start);
  return e;
}

std::optional<std::vector<std::uint8_t>> encode(const Message& message) {
  std::vector<std::uint8_t> out;
  if (encode(message, out) != Error::none) return std::nullopt;
  return out;
}

Error decode(std::span<const std::uint8_t> bytes, Message& out) {
  Reader r(bytes);
  std::uint16_t type = 0;
  std::uint16_t length = 0;
  if (!r.u16(type) || !r.u16(length)) return Error::truncated;
  if (length > r.left()) return Error::truncated;
  if (length < r.left()) return Error::trailing_bytes;
  std::span<const std::uint8_t> body_bytes;
  r.take(length, body_bytes);
  Reader body(body_bytes);

  switch (static_cast<MessageType>(type)) {
    case MessageType::hello: return decode_as<Hello>(body, out);
    case MessageType::welcome: return decode_as<Welcome>(body, out);
    case MessageType::refused: return decode_as<Refused>(body, out);
    case MessageType::join_challenge: return decode_as<JoinChallenge>(body, out);
    case MessageType::join_proof: return decode_as<JoinProof>(body, out);
    case MessageType::rejoin_token: return decode_as<RejoinToken>(body, out);
    case MessageType::rejoin_claim: return decode_as<RejoinClaim>(body, out);
    case MessageType::player_joined: return decode_as<PlayerJoined>(body, out);
    case MessageType::player_left: return decode_as<PlayerLeft>(body, out);
    case MessageType::ping: return decode_as<Ping>(body, out);
    case MessageType::pong: return decode_as<Pong>(body, out);
    case MessageType::player_status: return decode_as<PlayerStatus>(body, out);
    case MessageType::chat: return decode_as<Chat>(body, out);
    case MessageType::whisper: return decode_as<Whisper>(body, out);
    case MessageType::report_offer: return decode_as<ReportOffer>(body, out);
    case MessageType::event_ring: return decode_as<EventRing>(body, out);
    case MessageType::peer_offer: return decode_as<PeerOffer>(body, out);
    case MessageType::peer_link: return decode_as<PeerLink>(body, out);
    case MessageType::peer_end: return decode_as<PeerEnd>(body, out);
    case MessageType::steam_here: return decode_as<SteamHere>(body, out);
    case MessageType::steam_path: return decode_as<SteamPath>(body, out);
    case MessageType::pickup_share: return decode_as<PickupShare>(body, out);
    case MessageType::player_sample: return decode_as<PlayerSample>(body, out);
    case MessageType::test_payload: return decode_as<TestPayload>(body, out);
    case MessageType::join_partner: return decode_as<JoinPartner>(body, out);
    case MessageType::flag_set: return decode_as<FlagSet>(body, out);
    case MessageType::flag_state: return decode_as<FlagState>(body, out);
    case MessageType::flag_reset: return decode_as<FlagReset>(body, out);
    case MessageType::flag_load: return decode_as<FlagLoad>(body, out);
    case MessageType::flag_delta: return decode_as<FlagDelta>(body, out);
    case MessageType::flag_delta_ack: return decode_as<FlagDeltaAck>(body, out);
    case MessageType::flag_origin: return decode_as<FlagOrigin>(body, out);
    case MessageType::ocarina_note: return decode_as<OcarinaNote>(body, out);
    case MessageType::ocarina_sound: return decode_as<OcarinaSound>(body, out);
    case MessageType::ocarina_bend: return decode_as<OcarinaBend>(body, out);
    case MessageType::flag_digest: return decode_as<FlagDigest>(body, out);
    case MessageType::flag_digest_ask: return decode_as<FlagDigestAsk>(body, out);
    case MessageType::link_sound: return decode_as<LinkSound>(body, out);
    case MessageType::link_effect: return decode_as<LinkEffect>(body, out);
    case MessageType::enemy_sound: return decode_as<EnemySound>(body, out);
    case MessageType::rogue_wave: return decode_as<RogueWave>(body, out);
    case MessageType::player_look: return decode_as<PlayerLook>(body, out);
    case MessageType::save_ask: return decode_as<SaveAsk>(body, out);
    case MessageType::save_part: return decode_as<SavePart>(body, out);
    case MessageType::save_offer: return decode_as<SaveOffer>(body, out);
    case MessageType::save_offer_answer: return decode_as<SaveOfferAnswer>(body, out);
    case MessageType::pvp_mode: return decode_as<PvpMode>(body, out);
    case MessageType::party_wait_mode: return decode_as<PartyWaitMode>(body, out);
    case MessageType::difficulty: return decode_as<Difficulty>(body, out);
    case MessageType::boss_difficulty: return decode_as<BossDifficulty>(body, out);
    case MessageType::scene_enemies: return decode_as<SceneEnemies>(body, out);
    case MessageType::pvp_hit: return decode_as<PvpHit>(body, out);
    case MessageType::pvp_hurt: return decode_as<PvpHurt>(body, out);
    case MessageType::dbno_mode: return decode_as<DbnoMode>(body, out);
    case MessageType::dbno_state: return decode_as<DbnoStatus>(body, out);
    case MessageType::dbno_revive: return decode_as<DbnoRevive>(body, out);
    case MessageType::dbno_threat: return decode_as<DbnoThreat>(body, out);
    case MessageType::flag_snapshot: return decode_as<FlagSnapshot>(body, out);
    case MessageType::host: return decode_as<Host>(body, out);
    case MessageType::object_present: return decode_as<ObjectPresent>(body, out);
    case MessageType::object_owner: return decode_as<ObjectOwner>(body, out);
    case MessageType::handover_ask: return decode_as<HandoverAsk>(body, out);
    case MessageType::handover_state: return decode_as<HandoverState>(body, out);
    case MessageType::object_spawn: return decode_as<ObjectSpawn>(body, out);
    case MessageType::object_sample: return decode_as<ObjectSample>(body, out);
    case MessageType::object_pose: return decode_as<ObjectPose>(body, out);
    case MessageType::object_remove: return decode_as<ObjectRemove>(body, out);
    case MessageType::damage: return decode_as<Damage>(body, out);
    case MessageType::player_pose: return decode_as<PlayerPose>(body, out);
    case MessageType::player_ride: return decode_as<PlayerRide>(body, out);
    case MessageType::navi_sample: return decode_as<NaviSample>(body, out);
    case MessageType::navi_state: return decode_as<NaviState>(body, out);
    case MessageType::mirror_body: return decode_as<MirrorBody>(body, out);
    case MessageType::player_input: return decode_as<PlayerInput>(body, out);
    case MessageType::time_of_day: return decode_as<TimeOfDay>(body, out);
    case MessageType::object_group: return decode_as<ObjectGroup>(body, out);
    case MessageType::fish_lure: return decode_as<FishLure>(body, out);
    case MessageType::grass_cut: return decode_as<GrassCut>(body, out);
    case MessageType::world_break: return decode_as<WorldBreak>(body, out);
    case MessageType::world_move: return decode_as<WorldMove>(body, out);
    case MessageType::world_place: return decode_as<WorldPlace>(body, out);
    case MessageType::world_hit: return decode_as<WorldHit>(body, out);
    case MessageType::sign_cut: return decode_as<SignCut>(body, out);
    case MessageType::dungeon_event: return decode_as<DungeonEvent>(body, out);
    case MessageType::door_play: return decode_as<DoorPlay>(body, out);
    case MessageType::story_end: return decode_as<StoryEnd>(body, out);
    case MessageType::story_runs: return decode_as<StoryRuns>(body, out);
    case MessageType::switch_state: return decode_as<SwitchState>(body, out);
    case MessageType::platform_clock: return decode_as<PlatformClock>(body, out);
    case MessageType::platform_counter: return decode_as<PlatformCounter>(body, out);
    case MessageType::voice_frame: return decode_as<VoiceFrame>(body, out);
    case MessageType::mod_list: return decode_as<ModList>(body, out);
    case MessageType::mod_settings: return decode_as<ModSettings>(body, out);
    case MessageType::mod_data: return decode_as<ModData>(body, out);
    case MessageType::lobby_action: return decode_as<LobbyAction>(body, out);
    case MessageType::lobby_mutes: return decode_as<LobbyMutes>(body, out);
    case MessageType::lobby_result: return decode_as<LobbyResult>(body, out);
    case MessageType::lobby_bans: return decode_as<LobbyBans>(body, out);
    case MessageType::lobby_ban_edit: return decode_as<LobbyBanEdit>(body, out);
    case MessageType::join_knock: return decode_as<JoinKnock>(body, out);
    case MessageType::join_allow: return decode_as<JoinAllow>(body, out);
    case MessageType::host_id: return decode_as<HostId>(body, out);
    case MessageType::player_id: return decode_as<PlayerId>(body, out);
    case MessageType::bomb_take: return decode_as<BombTake>(body, out);
    case MessageType::bomb_answer: return decode_as<BombAnswer>(body, out);
    case MessageType::bomb_share: return decode_as<BombShare>(body, out);
    case MessageType::lift_ask: return decode_as<LiftAsk>(body, out);
    case MessageType::lift_answer: return decode_as<LiftAnswer>(body, out);
    case MessageType::lift_place: return decode_as<LiftPlace>(body, out);
    case MessageType::lift_share: return decode_as<LiftShare>(body, out);
    case MessageType::pvp_strike: return decode_as<PvpStrike>(body, out);
    case MessageType::pvp_result: return decode_as<PvpResult>(body, out);
    case MessageType::pvp_native: return decode_as<PvpNative>(body, out);
    case MessageType::local_join: return decode_as<LocalJoin>(body, out);
    case MessageType::local_joined: return decode_as<LocalJoined>(body, out);
    case MessageType::local_leave: return decode_as<LocalLeave>(body, out);
    case MessageType::local_sample: return decode_as<LocalSample>(body, out);
    case MessageType::local_message: return decode_as<LocalMessage>(body, out);
    case MessageType::boss_scene: return decode_as<BossScene>(body, out);
    case MessageType::boss_heart: return decode_as<BossHeart>(body, out);
    case MessageType::boss_alive: return decode_as<BossAlive>(body, out);
    case MessageType::emote: return decode_as<Emote>(body, out);
    case MessageType::player_name: return decode_as<PlayerName>(body, out);
    case MessageType::player_form: return decode_as<PlayerForm>(body, out);
    case MessageType::form_moves: return decode_as<FormMoves>(body, out);
    case MessageType::kill_credit: return decode_as<KillCredit>(body, out);
    case MessageType::kill_owed: return decode_as<KillOwed>(body, out);
    case MessageType::grab_state: return decode_as<GrabState>(body, out);
    case MessageType::horse_hit: return decode_as<HorseHit>(body, out);
    case MessageType::side_pick: return decode_as<SidePick>(body, out);
    case MessageType::side_state: return decode_as<SideState>(body, out);
    case MessageType::possess_ask: return decode_as<PossessAsk>(body, out);
    case MessageType::possess_state: return decode_as<PossessState>(body, out);
    case MessageType::round_state: return decode_as<RoundState>(body, out);
    case MessageType::side_set: return decode_as<SideSet>(body, out);
    case MessageType::hv_score: return decode_as<HvScore>(body, out);
    case MessageType::hv_ready: return decode_as<HvReady>(body, out);
    case MessageType::hv_preflight: return decode_as<HvPreflight>(body, out);
    case MessageType::hv_setup: return decode_as<HvSetup>(body, out);
    case MessageType::malice_state: return decode_as<MaliceState>(body, out);
    case MessageType::raise_ask: return decode_as<RaiseAsk>(body, out);
    case MessageType::drop_spawn: return decode_as<DropSpawn>(body, out);
    case MessageType::drop_take: return decode_as<DropTake>(body, out);
    case MessageType::drop_ask: return decode_as<DropAsk>(body, out);
    case MessageType::boss_room: return decode_as<BossRoom>(body, out);
    case MessageType::player_equip: return decode_as<PlayerEquip>(body, out);
    case MessageType::player_life: return decode_as<PlayerLife>(body, out);
  }
  return Error::unknown_type;
}

std::optional<std::uint16_t> hello_protocol_version(
    std::span<const std::uint8_t> bytes) {
  Reader r(bytes);
  std::uint16_t type = 0;
  std::uint16_t length = 0;
  std::uint16_t version = 0;
  if (!r.u16(type) || !r.u16(length)) return std::nullopt;
  if (type != static_cast<std::uint16_t>(MessageType::hello)) return std::nullopt;
  if (length < 2 || !r.u16(version)) return std::nullopt;
  return version;
}

std::optional<Hello> hello_opening(std::span<const std::uint8_t> bytes) {
  if (!hello_protocol_version(bytes)) return std::nullopt;
  Reader r(bytes.subspan(4));  // (after the type and the length)
  Hello m;
  if (!r.u16(m.protocol_version) || r.str(m.build_id, kMaxBuildIdChars) != Error::none ||
      r.str(m.game_build_id, kMaxGameBuildIdChars) != Error::none ||
      r.str(m.game_version, kMaxGameVersionChars) != Error::none ||
      r.str(m.nickname, kMaxNicknameChars) != Error::none) {
    return std::nullopt;
  }
  return m;
}

std::optional<RefuseReason> check_hello(const Hello& hello,
                                        std::string_view expected_game_build_id) {
  if (hello.protocol_version != kProtocolVersion) {
    return RefuseReason::wrong_protocol_version;
  }
  if (hello.game_build_id != expected_game_build_id) {
    return RefuseReason::wrong_game_build;
  }
  return std::nullopt;
}

bool GrassCut::operator==(const GrassCut& o) const {
  if (player_number != o.player_number || scene != o.scene || flags != o.flags ||
      !same_float(radius, o.radius)) {
    return false;
  }
  for (std::size_t i = 0; i < 3; ++i) {
    if (!same_float(position[i], o.position[i])) return false;
    for (std::size_t j = 0; j < 3; ++j) {
      if (!same_float(sweep[i][j], o.sweep[i][j])) return false;
    }
  }
  return true;
}

}  // namespace coop::protocol

namespace coop::protocol {

bool is_mod_id(std::string_view id) { return valid_mod_id(id); }
bool is_mod_key(std::string_view key) { return valid_mod_key(key); }

std::uint32_t flag_hash(std::string_view name) {
  // MurmurHash3_x86_32 (Austin Appleby, public domain), seed 0, written out
  // here so every build hashes a name the same way, whatever the host.
  constexpr std::uint32_t c1 = 0xcc9e2d51;
  constexpr std::uint32_t c2 = 0x1b873593;
  const auto* p = reinterpret_cast<const unsigned char*>(name.data());
  const std::size_t n = name.size();
  std::uint32_t h = 0;
  std::size_t i = 0;
  for (; i + 4 <= n; i += 4) {
    std::uint32_t k = static_cast<std::uint32_t>(p[i]) |
                      (static_cast<std::uint32_t>(p[i + 1]) << 8) |
                      (static_cast<std::uint32_t>(p[i + 2]) << 16) |
                      (static_cast<std::uint32_t>(p[i + 3]) << 24);
    k *= c1;
    k = std::rotl(k, 15);
    k *= c2;
    h ^= k;
    h = std::rotl(h, 13);
    h = h * 5 + 0xe6546b64;
  }
  std::uint32_t k = 0;
  switch (n & 3) {
    case 3: k ^= static_cast<std::uint32_t>(p[i + 2]) << 16; [[fallthrough]];
    case 2: k ^= static_cast<std::uint32_t>(p[i + 1]) << 8; [[fallthrough]];
    case 1:
      k ^= p[i];
      k *= c1;
      k = std::rotl(k, 15);
      k *= c2;
      h ^= k;
  }
  h ^= static_cast<std::uint32_t>(n);
  h ^= h >> 16;
  h *= 0x85ebca6b;
  h ^= h >> 13;
  h *= 0xc2b2ae35;
  h ^= h >> 16;
  return h;
}

bool valid_flag(const FlagEntry& e) {
  switch (e.key.kind) {
    case FlagKeyKind::named:
      if (e.key.key != 0 || e.key.table != 0) return false;
      break;
    case FlagKeyKind::key64:
      if (e.key.hash != 0 || e.key.index != 0) return false;
      if (e.kind != FlagKind::boolean) return false;
      break;
    default:
      return false;
  }
  switch (e.kind) {
    case FlagKind::boolean:
      return e.value <= 1;
    case FlagKind::int32:
    case FlagKind::uint32:
    case FlagKind::count_delta:  // key64 is refused above: always a bool
      return true;
    case FlagKind::float32:
      return std::isfinite(std::bit_cast<float>(e.value));
  }
  return false;
}

std::optional<std::vector<FlagSnapshot>> split_snapshot(
    std::span<const FlagEntry> flags) {
  const std::size_t parts =
      flags.empty() ? 1 : (flags.size() + kMaxFlagEntries - 1) / kMaxFlagEntries;
  if (parts > kMaxU16 || has_duplicate(flags)) return std::nullopt;
  std::vector<FlagSnapshot> out(parts);
  for (std::size_t i = 0; i < parts; ++i) {
    out[i].part = static_cast<std::uint16_t>(i);
    out[i].part_count = static_cast<std::uint16_t>(parts);
    const std::size_t from = i * kMaxFlagEntries;
    const std::size_t to = std::min(flags.size(), from + kMaxFlagEntries);
    out[i].flags.assign(flags.begin() + static_cast<std::ptrdiff_t>(from),
                        flags.begin() + static_cast<std::ptrdiff_t>(to));
  }
  return out;
}

bool local_sample_carries(MessageType type) {
  return type == MessageType::player_sample || type == MessageType::player_pose ||
         type == MessageType::player_ride;
}

bool local_message_carries(MessageType type) {
  // design-trial-seats-0145 S3: and a seat's down state and revive hold (protocol 27, no layout change).
  return type == MessageType::player_status || type == MessageType::player_equip ||
         type == MessageType::player_life || type == MessageType::ocarina_note ||
         type == MessageType::dbno_state || type == MessageType::dbno_revive;
}

std::optional<Message> local_envelope(std::uint8_t seat, const Message& inner) {
  const MessageType type = type_of(inner);
  const bool sample = local_sample_carries(type);
  if (!sample && !local_message_carries(type)) return std::nullopt;
  std::vector<std::uint8_t> bytes;
  if (encode(inner, bytes) != Error::none) return std::nullopt;
  Message envelope = sample ? Message{LocalSample{seat, std::move(bytes)}} : Message{LocalMessage{seat, std::move(bytes)}};
  std::vector<std::uint8_t> check;
  if (encode(envelope, check) != Error::none) return std::nullopt;   // (a bad seat)
  return envelope;
}

std::optional<Message> local_inner(const Message& envelope) {
  const std::vector<std::uint8_t>* inner = nullptr;
  if (const auto* s = std::get_if<LocalSample>(&envelope)) inner = &s->inner;
  if (const auto* m = std::get_if<LocalMessage>(&envelope)) inner = &m->inner;
  Message out;
  if (inner == nullptr || decode(*inner, out) != Error::none) return std::nullopt;
  return out;
}

}  // namespace coop::protocol
