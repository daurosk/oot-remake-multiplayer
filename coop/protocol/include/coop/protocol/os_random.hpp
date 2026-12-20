// Random bytes from the OS's cryptographic source (BCryptGenRandom, getrandom,
// arc4random_buf): the one source for keys, tokens, codes and ids.
// Not std::random_device: on Linux it can read the CPU's own generator, which
// was seen to give 0 far too often on one PC.
// Each call stops the program if there is no random source: a guessable key is
// worse than stopping.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace coop::protocol {

void os_random(std::span<std::uint8_t> out);  // fills all of out
std::uint32_t os_random_u32();
std::uint64_t os_random_u64();

// fix-weak-stored-keys-0144: a value kept from before os_random, drawn as 32-bit words from std::random_device, which on
// Linux (libstdc++) read the CPU's RDSEED, and that gave 0 about half the time on Zen 5 CPUs. Such a value shows a whole
// zero word at a draw boundary; a true random value of n words shows one with chance about n * 2^-32 (4 words: 2^-30).
// zero_draw: each 4-byte group from the start; zero_draw_hex: each 8-digit group (a length not a multiple of 8, or a
// character not a hex digit: false). Only Linux builds made such values (kOldDrawsMayBeWeak): Windows and Wine (the
// MSVC build: rand_s) and the Switch (its own source) never did, so their files are never touched.
bool zero_draw(std::span<const std::uint8_t> bytes);
bool zero_draw_hex(std::string_view hex);
#if defined(__linux__)
inline constexpr bool kOldDrawsMayBeWeak = true;
#else
inline constexpr bool kOldDrawsMayBeWeak = false;
#endif

}  // namespace coop::protocol
