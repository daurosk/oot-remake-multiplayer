#include "coop/protocol/path_probe.hpp"

#include <algorithm>

#include "monocypher.h"

namespace coop::protocol {

namespace {
constexpr std::size_t kSigned = kPathProbeBytes - 16;

void put32(std::uint8_t* p, std::uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i));
}
void put64(std::uint8_t* p, std::uint64_t v) {
  for (int i = 0; i < 8; ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i));
}
std::uint32_t get32(const std::uint8_t* p) {
  std::uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(p[i]) << (8 * i);
  return v;
}
std::uint64_t get64(const std::uint8_t* p) {
  std::uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(p[i]) << (8 * i);
  return v;
}
}  // namespace

std::array<std::uint8_t, kPathProbeBytes> encode_probe(const PathProbe& probe, const PathKey& key) {
  std::array<std::uint8_t, kPathProbeBytes> out{};
  std::copy(kPathProbeMagic.begin(), kPathProbeMagic.end(), out.begin());
  out[4] = static_cast<std::uint8_t>(probe.kind);
  put32(out.data() + 5, probe.path);
  put32(out.data() + 9, probe.serial);
  put64(out.data() + 13, probe.time);
  crypto_blake2b_keyed(out.data() + kSigned, 16, key.data(), key.size(), out.data(), kSigned);
  return out;
}

bool looks_like_probe(std::span<const std::uint8_t> d) {
  return d.size() == kPathProbeBytes && std::equal(kPathProbeMagic.begin(), kPathProbeMagic.end(), d.begin());
}

std::optional<std::uint32_t> probe_path(std::span<const std::uint8_t> d) {
  if (!looks_like_probe(d)) return std::nullopt;
  return get32(d.data() + 5);
}

std::optional<PathProbe> read_probe(std::span<const std::uint8_t> d, const PathKey& key) {
  if (!looks_like_probe(d) || d[4] > static_cast<std::uint8_t>(ProbeKind::moved)) return std::nullopt;
  std::array<std::uint8_t, 16> mac{};
  crypto_blake2b_keyed(mac.data(), mac.size(), key.data(), key.size(), d.data(), kSigned);
  if (crypto_verify16(mac.data(), d.data() + kSigned) != 0) return std::nullopt;
  PathProbe p;
  p.kind = static_cast<ProbeKind>(d[4]);
  p.path = get32(d.data() + 5);
  p.serial = get32(d.data() + 9);
  p.time = get64(d.data() + 13);
  return p;
}

bool ProbeWindow::take(std::uint32_t serial) {
  if (serial == 0) return false;
  if (serial > newest_) {
    const std::uint32_t shift = serial - newest_;
    seen_ = shift >= 64 ? 0 : seen_ << shift;
    seen_ |= 1;
    newest_ = serial;
    return true;
  }
  const std::uint32_t back = newest_ - serial;
  if (back >= 64) return false;
  const std::uint64_t bit = std::uint64_t{1} << back;
  if ((seen_ & bit) != 0) return false;
  seen_ |= bit;
  return true;
}

}  // namespace coop::protocol
