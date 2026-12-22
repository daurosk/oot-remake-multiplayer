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

// The first rough sample, from HELLO out and WELCOME back. A join held for the host's answer (or the seed check) stamps
// WELCOME at the let-in, near the end of that wait, so the midpoint would be half the wait ahead: at most the last
// kWelcomeRoundUs count as the way there and back. Our server time is then at most half of that ahead, under
// SlewedTime's step bound: it never steps back at the first PONG, so nothing stamped or timed by it before stands in the
// way of what comes after (review-fix-late-stamp-title-0152). The round trip stays the whole one: any PONG is better.
inline constexpr std::uint64_t kWelcomeRoundUs = 200'000;
std::optional<ClockSample> welcome_sample(std::uint64_t hello_sent_us, std::uint64_t server_us, std::uint64_t now_us);

// Keeps the last few samples. The round trip it reports is the latest one;
// the offset is the one from the sample with the shortest round trip in the
// window, which is the least wrong.
class ClockEstimator {
 public:
  // 40 PINGs at 4 a second: the best round trip of the last 10 s (it was 8, 2 s: the offset moved 5x as often;
  // design-sync-smoothness-0152 phase 1).
  static constexpr std::size_t kWindow = 40;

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

// The offset the client USES (Client::server_now_us, to_server_time, to_client_time), slewed toward the estimator's
// (design-sync-smoothness-0152 phase 1, C1). The estimator's offset moves whenever its best sample leaves the window or a
// better one comes, by up to half a round trip either way. Used as it is, every remote thing (players, enemies,
// platforms, shots) froze while the time was held after a drop (the old hold, at most 250 ms), or lurched together
// after a rise. Now each read moves the shown offset toward the estimator's by at most kRatePercent of the local time
// passed since the read before (20 ms a second): server time runs at 0.98 to 1.02 of the local clock, never stands
// still and never goes back (fix-event-wait-log-underflow-0144: an unsigned (now - then) of two reads wrapped to
// ~1.8e19 us after a drop). One step instead: the first estimate after reset() (a WELCOME: maybe another server's
// clock), and a difference over kMaxSlewUs, which is not a better sample but a wrong first one (review-0144-kq: a join
// the host approved, or one held for the seed check, stamps WELCOME at the let-in, so the HELLO/WELCOME sample is half
// the wait ahead and the first PONG lowers the offset by seconds; slewed, that would take minutes). Same bound as the
// old hold and the sampler's own floor (kFrameAgeMaxUs). A step back of more than kMaxSlewUs may still go back in time,
// as the old hold did past its bound.
// The first kSettleUs after the first estimate slew at kSettlePercent instead: a WELCOME held for less than half a second
// (a quick yes, a HELLO sent again) is up to 250 ms ahead, under the step bound. At 2 % that took 12 s, with our time so
// far ahead that the others' samples ran out (they stand or run on); at 20 % it is gone in about a second.
class SlewedTime {
 public:
  static constexpr std::uint64_t kMaxSlewUs = 250'000;
  static constexpr std::uint64_t kRatePercent = 2;
  static constexpr std::uint64_t kSettlePercent = 20;
  static constexpr std::uint64_t kSettleUs = 3'000'000;

  // The offset to use at local time local_us, with the estimator's offset target_us.
  std::int64_t offset(std::uint64_t local_us, std::int64_t target_us);
  void reset();

  bool started() const { return started_; }
  // For the smoothness log line (design-sync-smoothness-0152 P0): steps taken since the start (the first estimate
  // included), and the largest step (us).
  std::uint64_t steps() const { return steps_; }
  std::uint64_t largest_step_us() const { return largest_step_us_; }

 private:
  bool started_ = false;
  std::int64_t shown_ = 0;
  std::uint64_t started_at_ = 0;  // local time of the first estimate
  std::uint64_t at_ = 0;  // local time up to which the slew budget is spent
  std::uint64_t steps_ = 0;
  std::uint64_t largest_step_us_ = 0;
};

// Client time to server time and back, with the offset from the estimator.
// Saturates at 0 and at the u64 maximum instead of wrapping.
std::uint64_t apply_offset(std::uint64_t time_us, std::int64_t offset_us);

}  // namespace coop::net
