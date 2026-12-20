#pragma once

// Round trip and clock offset from PING and PONG (docs/protocol.md,
// "Keep-alive and clock"). Pure maths on numbers, no sockets, so it can be
// tested on fixed values.
//
// The client sends PING at its time t0. The server answers PONG with t0
// echoed and its own time t1. The client receives the PONG at its time t2.
//   round trip = t2 - t0
//   offset     = t1 - (t0 + t2) / 2   (server clock minus client clock)
// The offset assumes the two directions take the same time; the error is at
// most half the round trip, so the estimator trusts the sample with the
// shortest round trip among the recent ones.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace coop::net {

struct ClockSample {
  std::uint64_t round_trip_us = 0;
  std::int64_t offset_us = 0;  // server time minus client time
  bool operator==(const ClockSample&) const = default;
};

// One sample from the three times. Nothing when t2 is before t0 (a PONG
// that does not answer one of our PINGs, or a clock that went backwards).
std::optional<ClockSample> clock_sample(std::uint64_t t0_client_send,
                                        std::uint64_t t1_server,
                                        std::uint64_t t2_client_receive);

// Keeps the last few samples. The round trip it reports is the latest one;
// the offset is the one from the sample with the shortest round trip in the
// window, which is the least wrong.
class ClockEstimator {
 public:
  static constexpr std::size_t kWindow = 8;

  void add(const ClockSample& sample);
  void reset();

  bool has_estimate() const { return count_ > 0; }
  std::optional<std::uint64_t> round_trip_us() const;
  std::optional<std::int64_t> offset_us() const;

 private:
  std::array<ClockSample, kWindow> samples_{};
  std::size_t next_ = 0;
  std::size_t count_ = 0;
  ClockSample latest_{};
};

// Server time read again and again from one estimate (Client::server_now_us): never earlier than the read before.
// The estimator's offset moves whenever its best sample leaves the window or a better one comes, by up to half a
// round trip either way; a read after a drop was before the read before it, and every unsigned (now - then) of two
// reads wrapped to ~1.8e19 us (fix-event-wait-log-underflow-0144: "still in its event after 18446744073710 s", and
// each "now - then >= period" check fired at once). After a drop the time is held until the clock catches up (at
// most the drop). reset() when a new estimate starts (a WELCOME: maybe another server's clock).
// A drop over kMaxHoldUs is not a better sample but a wrong first one (review-0144-kq: a join the host approved, or
// one held for the seed check, stamps WELCOME at the let-in, so the HELLO/WELCOME sample is half the wait ahead and
// the first PONG lowers the offset by seconds): the time steps back once instead of standing still that long
// (puppets, sample stamps and timers would all freeze). Same bound as the sampler's own floor (kFrameAgeMaxUs).
class MonotonicTime {
 public:
  static constexpr std::uint64_t kMaxHoldUs = 250'000;
  std::uint64_t read(std::uint64_t time_us) {
    if (time_us > last_ || last_ - time_us > kMaxHoldUs) last_ = time_us;
    return last_;
  }
  void reset() { last_ = 0; }

 private:
  std::uint64_t last_ = 0;
};

// Client time to server time and back, with the offset from the estimator.
// Saturates at 0 and at the u64 maximum instead of wrapping.
std::uint64_t apply_offset(std::uint64_t time_us, std::int64_t offset_us);

}  // namespace coop::net
