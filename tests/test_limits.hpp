// Time limits of tests that wait on real threads and sockets, made longer under a sanitizer.
//
// A sanitizer build runs every memory access through its runtime (ThreadSanitizer: several times slower), and CI
// runs the tests of a sanitizer job side by side on a few cores. A limit a plain build meets with room to spare can
// then run out with nothing wrong (fix-tsan-host-menu-0144: Host's start under tsan on a loaded runner). Tests scale
// their limits here, in one place, instead of a bigger number in each wait.
#pragma once

namespace coop_test {

#if defined(__SANITIZE_THREAD__)
inline constexpr int kSanitizerFactor = 4;
#elif defined(__SANITIZE_ADDRESS__)
inline constexpr int kSanitizerFactor = 2;
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
inline constexpr int kSanitizerFactor = 4;
#elif __has_feature(address_sanitizer)
inline constexpr int kSanitizerFactor = 2;
#else
inline constexpr int kSanitizerFactor = 1;
#endif
#else
inline constexpr int kSanitizerFactor = 1;
#endif

// A wait's limit in ms for this build.
inline constexpr int limit_ms(int ms) { return ms * kSanitizerFactor; }

}  // namespace coop_test
