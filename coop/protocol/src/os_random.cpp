#include "coop/protocol/os_random.hpp"

#include <array>
#include <bit>
#include <cerrno>
#include <cstddef>
#include <exception>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#elif defined(__APPLE__)
#include <cstdlib>
#else
#include <sys/random.h>
#endif

namespace coop::protocol {

void os_random(std::span<std::uint8_t> out) {
  if (out.empty()) return;
#if defined(_WIN32)
  if (BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()),
                      BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
    std::terminate();  // no random source: a guessable key is worse than stopping
  }
#elif defined(__APPLE__)
  arc4random_buf(out.data(), out.size());
#else
  std::size_t got = 0;
  while (got < out.size()) {
    const ssize_t n = getrandom(out.data() + got, out.size() - got, 0);
    if (n < 0) {
      if (errno == EINTR) continue;
      std::terminate();  // no random source: a guessable key is worse than stopping
    }
    got += static_cast<std::size_t>(n);
  }
#endif
}

std::uint32_t os_random_u32() {
  std::array<std::uint8_t, 4> b{};
  os_random(b);
  return std::bit_cast<std::uint32_t>(b);
}

std::uint64_t os_random_u64() {
  std::array<std::uint8_t, 8> b{};
  os_random(b);
  return std::bit_cast<std::uint64_t>(b);
}

bool zero_draw(std::span<const std::uint8_t> bytes) {
  for (std::size_t i = 0; i + 4 <= bytes.size(); i += 4) {
    if ((bytes[i] | bytes[i + 1] | bytes[i + 2] | bytes[i + 3]) == 0) return true;
  }
  return false;
}

bool zero_draw_hex(std::string_view hex) {
  if (hex.empty() || hex.size() % 8 != 0 || hex.find_first_not_of("0123456789abcdefABCDEF") != std::string_view::npos) {
    return false;
  }
  for (std::size_t i = 0; i < hex.size(); i += 8) {
    if (hex.substr(i, 8) == "00000000") return true;
  }
  return false;
}

}  // namespace coop::protocol
