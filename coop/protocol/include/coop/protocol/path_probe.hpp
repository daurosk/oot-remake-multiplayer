#pragma once
// Way probes (design-direct-connection-0144): small signed datagrams a game sends beside ENet on each way it has to
// its server (today's way, and the Steam way of STEAM_PATH), so it can measure both. Not an ENet message: "OCM" and a
// version, as the punches' "OCP" (server/punch.hpp), whose first byte ENet never sends at our peer count, so the
// relay and the join helper carry them as they carry any datagram, and the server's intercept takes them before ENet.
//   "OCM" 1 | u8 kind | u32 path | u32 serial | u64 time | 16-byte MAC
// little-endian; the MAC is BLAKE2b keyed by the path key (STEAM_PATH) over the 21 bytes before it. An answer is
// never bigger than its ask. No address, no Steam id.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace coop::protocol {

inline constexpr std::array<std::uint8_t, 4> kPathProbeMagic = {'O', 'C', 'M', 1};
inline constexpr std::size_t kPathProbeBytes = 4 + 1 + 4 + 4 + 8 + 16;
using PathKey = std::array<std::uint8_t, 32>;

// ask: game -> server; answer: server -> game, the ask's serial and time. move: game -> server on the way it wants
// the session on; moved: server -> game on that way, the move's serial and time (phase 2, coop/net/path_pair.hpp).
enum class ProbeKind : std::uint8_t { ask = 0, answer = 1, move = 2, moved = 3 };

struct PathProbe {
  ProbeKind kind = ProbeKind::ask;
  std::uint32_t path = 0;
  std::uint32_t serial = 0;
  std::uint64_t time = 0;   // the asker's own clock (an answer gives it back)
  bool operator==(const PathProbe&) const = default;
};

std::array<std::uint8_t, kPathProbeBytes> encode_probe(const PathProbe& probe, const PathKey& key);
// The magic and the size: a probe (signed or not).
bool looks_like_probe(std::span<const std::uint8_t> datagram);
// The path number, unchecked (to find its key); nullopt when it does not look like a probe.
std::optional<std::uint32_t> probe_path(std::span<const std::uint8_t> datagram);
// The probe when it is one, signed with this key, of a known kind; nullopt otherwise.
std::optional<PathProbe> read_probe(std::span<const std::uint8_t> datagram, const PathKey& key);

// The serials a side took already, so an old one gets nothing (a replayed probe). Probes on two ways overtake each
// other, so a serial a little older than the newest is still taken once: a window of 64 behind it.
class ProbeWindow {
 public:
  // True (and remembered) when this serial was not taken yet and is not too old; serial 0 never.
  bool take(std::uint32_t serial);

 private:
  std::uint32_t newest_ = 0;
  std::uint64_t seen_ = 0;   // bit n: newest_ - n taken
};

}  // namespace coop::protocol
