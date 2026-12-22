#pragma once

// The wire basics every message area uses: port, sizes, channels, Vec3/Quat.
// One area of messages.hpp (docs/protocol.md): include the areas a file reads; messages.hpp holds them all
// plus MessageType and the Message variant, so a new message rebuilds only its area's readers and the codec's.

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace coop::protocol {

inline constexpr std::uint16_t kDefaultPort = 27510;
inline constexpr std::uint8_t kMaxPlayers = 16;  // protocol 11; 4 before

// Size of the message header: u16 type, u16 length.
inline constexpr std::size_t kHeaderSize = 4;
// Size of a component header: u16 id, u16 length.
inline constexpr std::size_t kComponentHeaderSize = 4;

// Maximum lengths of string fields, in Unicode characters (code points).
// A string may also never be longer than 4 bytes per character, must be valid
// UTF-8 and holds no control characters (U+0000-U+001F, U+007F-U+009F).
inline constexpr std::size_t kMaxBuildIdChars = 64;

// A client's name for HELLO's build_id (docs/crossplay.md) cut to kMaxBuildIdChars characters, so a long version text
// (a long `git describe`, a launcher's own version) never keeps the HELLO from being encoded and the player from
// joining. Cut at a character's start, never inside a UTF-8 sequence.
inline std::string clamp_build_id(std::string_view id) {
  std::size_t chars = 0;
  for (std::size_t i = 0; i < id.size(); ++i) {
    if ((static_cast<unsigned char>(id[i]) & 0xC0) != 0x80 && chars++ == kMaxBuildIdChars) {
      return std::string(id.substr(0, i));
    }
  }
  return std::string(id);
}
// The co-op release a HELLO's build_id names (docs/crossplay.md): its first word that is a version, "v0.11.7" or
// "0.11.7" (at least two numbers with dots), without a `git describe` tail ("-86-gab12cd34", "-dirty"); "" when it names
// none (a launcher's own name, a commit alone, a test tool). Two games of different releases are not let play together.
inline std::string coop_release(std::string_view id) {
  std::size_t at = 0;
  while (at < id.size()) {
    const std::size_t end = (std::min)(id.find(' ', at), id.size());   // (parenthesised: windows.h's min macro)
    std::string_view word = id.substr(at, end - at);
    at = end + 1;
    if (word.starts_with('v') || word.starts_with('V')) word.remove_prefix(1);
    word = word.substr(0, word.find('-'));
    std::size_t dots = 0;
    bool ok = !word.empty() && word.front() != '.' && word.back() != '.';
    for (std::size_t i = 0; ok && i < word.size(); ++i) {
      if (word[i] == '.') {
        ok = word[i - 1] != '.';
        ++dots;
      } else {
        ok = word[i] >= '0' && word[i] <= '9';
      }
    }
    if (ok && dots >= 1) return "v" + std::string(word);
  }
  return {};
}
inline constexpr std::size_t kMaxGameBuildIdChars = 32;
inline constexpr std::size_t kMaxGameVersionChars = 16;
inline constexpr std::size_t kMaxNicknameChars = 16;
inline constexpr std::size_t kMaxChatChars = 200;
inline constexpr std::size_t kMaxSceneChars = 64;
inline constexpr std::size_t kMaxAnimationChars = 64;

// ENet channels (docs/protocol.md, "Transport").
inline constexpr std::uint8_t kChannelSession = 0;
inline constexpr std::uint8_t kChannelProgress = 1;
inline constexpr std::uint8_t kChannelOwnership = 2;
inline constexpr std::uint8_t kChannelPlayerSamples = 3;
inline constexpr std::uint8_t kChannelObjectSamples = 4;
// Proximity voice chat (VOICE_FRAME), unreliable: its own channel, so a late
// voice packet never holds up or drops a pose or object sample.
inline constexpr std::uint8_t kChannelVoice = 5;
inline constexpr std::uint8_t kChannelCount = 6;
// The largest UDP payload ENet puts in one datagram (its MTU), on the server
// and in every game; ENet takes the smaller of the two sides, so either side
// alone is enough. ENet's default of 1392 makes 1420-byte IP packets, more
// than a VPN adapter carries (Hamachi about 1404, Tailscale 1280): those were
// split or dropped, and a large reliable message (a snapshot) was sent again
// until the connection timed out (issue 143). A home line can be smaller
// still: a DS-Lite (IPv4 in IPv6) or PPPoE tunnel, one reporter's at 1200
// bytes, where 1200-byte datagrams (1228-byte packets) did not fit either.
// 1100 + 28 header bytes fits them all. Not part of the protocol version:
// ENet agrees on it at connect.
inline constexpr std::uint32_t kDatagramBytes = 1100;

// Player numbers are 1 to 4. In PLAYER_STATUS, CHAT and PLAYER_SAMPLE a
// client sends 0 ("me"); the server fills in the sender's number when it
// relays the message to the others.
inline constexpr std::uint8_t kPlayerSelf = 0;

// The time of a sample is on the server clock, not the sender's: the server
// relays it unchanged, and a receiver can place it only on a clock everyone
// shares. The sender works it out from its own clock and its offset estimate
// (coop::net::Client::server_now_us or to_server_time).
struct SampleTime {
  std::uint64_t server_time_us = 0;
  std::uint32_t sequence = 0;
  bool operator==(const SampleTime&) const = default;
};

// design-sync-smoothness-0152 P2: a stamp (server time) older than the newest one taken for the same stream, and at
// most kLateStampUs behind it: a packet that came late (sent order-free, messages.hpp order_free), never to be taken
// as the newest. Further behind is the sender's clock set back, and taken. 0 (no stamp) is never late.
inline constexpr std::uint64_t kLateStampUs = 2'000'000;
constexpr bool late_stamp(std::uint64_t stamp, std::uint64_t newest) {
  return stamp != 0 && stamp < newest && newest - stamp <= kLateStampUs;
}
// The same for a stream that counts its sends (PLAYER_SAMPLE, Link's body PLAYER_POSE): an older stamp with a newer
// sequence is the sender's clock moved back a little, not a late packet, and is taken. Sequence 0: by stamp alone.
constexpr bool late_stamp(const SampleTime& t, const SampleTime& newest) {
  return late_stamp(t.server_time_us, newest.server_time_us) &&
         (t.sequence == 0 || newest.sequence == 0 || static_cast<std::int32_t>(t.sequence - newest.sequence) < 0);
}

using Vec3 = std::array<float, 3>;
using Quat = std::array<float, 4>;  // x, y, z, w

enum class Age : std::uint8_t {
  child = 0,
  adult = 1,
};

struct Animation {
  std::string name;
  float frame = 0.0f;
  float rate = 0.0f;
  bool operator==(const Animation&) const = default;
};

// design-enemy-status-looks P1/P2 (protocol 27): a body's bad condition as its owner's game has it now (frozen,
// burning, shocked ...: the game's own Condition component, lichii/hook/coop_status.h), so every other game puts its
// copy of that body into the same condition and the game draws its own ice / fire / sparks there. OBJECT_SAMPLE
// component 34 and PLAYER_SAMPLE component 13, the same 4 bytes: u8 kind (status_kind below: OUR numbers, mapped from
// the game's BadConditionType in one table), u8 flags (0; a reader ignores it), u16 left_ms (what the owner's game has
// left, at most kMaxStatusLeftMs, or kStatusNoTimer: held until told). Sent only while kind is not none: the sample
// after the end has no component. A reader treats a kind it does not know as none (no status).
namespace status_kind {
inline constexpr std::uint8_t none = 0;
inline constexpr std::uint8_t frozen = 1;
inline constexpr std::uint8_t burning = 2;
inline constexpr std::uint8_t shocked = 3;  // ElectricShock
inline constexpr std::uint8_t light_shock = 4;
inline constexpr std::uint8_t sleep_paralysis = 5;
inline constexpr std::uint8_t last = sleep_paralysis;
}  // namespace status_kind
inline constexpr std::uint16_t kMaxStatusLeftMs = 60'000;
inline constexpr std::uint16_t kStatusNoTimer = 0xffff;
struct StatusLook {
  std::uint8_t kind = status_kind::none;
  std::uint16_t left_ms = 0;
  bool operator==(const StatusLook&) const = default;
};

}  // namespace coop::protocol
