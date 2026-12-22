#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <limits>

#include "coop/net/clock.hpp"

using namespace coop::net;

TEST_CASE("clock sample: server ahead of the client") {
  // PING at 1000, server stamps 50500, PONG back at 2000.
  const auto s = clock_sample(1000, 50500, 2000);
  REQUIRE(s.has_value());
  CHECK(s->round_trip_us == 1000);
  CHECK(s->offset_us == 50500 - 1500);
}

TEST_CASE("clock sample: server behind the client") {
  const auto s = clock_sample(10000, 4000, 10400);
  REQUIRE(s.has_value());
  CHECK(s->round_trip_us == 400);
  CHECK(s->offset_us == 4000 - 10200);
}

TEST_CASE("clock sample: same clocks, odd round trip rounds down") {
  const auto s = clock_sample(100, 150, 201);
  REQUIRE(s.has_value());
  CHECK(s->round_trip_us == 101);
  CHECK(s->offset_us == 0);
}

TEST_CASE("clock sample: refused when the answer is before the question") {
  CHECK_FALSE(clock_sample(2000, 1500, 1999).has_value());
}

TEST_CASE("clock sample: refused when the offset does not fit") {
  constexpr auto kMax = std::numeric_limits<std::uint64_t>::max();
  CHECK_FALSE(clock_sample(0, kMax, 0).has_value());
  CHECK_FALSE(clock_sample(kMax, 0, kMax).has_value());
  // Large times that are close together are fine.
  const auto s = clock_sample(kMax - 10, kMax - 2, kMax);
  REQUIRE(s.has_value());
  CHECK(s->round_trip_us == 10);
  CHECK(s->offset_us == 3);
}

TEST_CASE("estimator: latest round trip, offset from the shortest one") {
  ClockEstimator e;
  CHECK_FALSE(e.has_estimate());
  CHECK_FALSE(e.round_trip_us().has_value());
  CHECK_FALSE(e.offset_us().has_value());

  e.add({3000, 900});
  e.add({1000, 1000});  // the best
  e.add({5000, 2500});
  CHECK(e.round_trip_us() == 5000u);
  CHECK(e.offset_us() == 1000);

  e.reset();
  CHECK_FALSE(e.has_estimate());
}

TEST_CASE("estimator: old samples leave the window") {
  ClockEstimator e;
  e.add({100, -7});  // best, but pushed out by the next eight
  for (int i = 0; i < static_cast<int>(ClockEstimator::kWindow); ++i) {
    e.add({static_cast<std::uint64_t>(1000 + i), i});
  }
  CHECK(e.offset_us() == 0);  // the 1000 us sample
  CHECK(e.round_trip_us() == 1000u + ClockEstimator::kWindow - 1);
}

TEST_CASE("apply offset: both ways and saturating") {
  constexpr auto kMax = std::numeric_limits<std::uint64_t>::max();
  CHECK(apply_offset(1000, 250) == 1250);
  CHECK(apply_offset(1000, -250) == 750);
  CHECK(apply_offset(100, -250) == 0);
  CHECK(apply_offset(kMax - 1, 5) == kMax);
  CHECK(apply_offset(5, std::numeric_limits<std::int64_t>::min()) == 0);
}

// design-sync-smoothness-0152 phase 1 (C1): the used offset slews toward the estimator's at most 2 % of the local
// time passed; it never stands still and never steps, except for its first estimate and a difference over 250 ms.
TEST_CASE("slewed time: first estimate taken at once, then slewed 2 %, reset forgets") {
  SlewedTime s;
  CHECK_FALSE(s.started());
  CHECK(s.offset(1'000'000, 5'000) == 5'000);  // the first: taken at once
  CHECK(s.steps() == 1u);
  CHECK(s.offset(4'100'000, 5'000) == 5'000);  // settled (kSettleUs)
  // The estimator drops 4 ms: 100 ms of local time pays 2 ms.
  CHECK(s.offset(4'200'000, 1'000) == 3'000);
  CHECK(s.offset(4'300'000, 1'000) == 1'000);
  CHECK(s.offset(4'400'000, 1'000) == 1'000);
  // A rise slews too.
  CHECK(s.offset(4'450'000, 3'000) == 2'000);
  CHECK(s.steps() == 1u);
  s.reset();
  CHECK_FALSE(s.started());
  CHECK(s.offset(10, -7'000'000) == -7'000'000);  // a new estimate (WELCOME): another server's clock
}

TEST_CASE("slewed time: frequent small reads still slew (the remainder is kept)") {
  SlewedTime s;
  s.offset(0, 0);
  s.offset(4'000'000, 0);  // settled
  std::int64_t shown = 0;
  for (std::uint64_t t = 1; t <= 100'000; ++t) shown = s.offset(4'000'000 + t, 100'000);  // a read every us for 100 ms
  CHECK(shown == 2'000);  // 2 % of 100 ms, though each read alone pays 0.02 us
}

TEST_CASE("slewed time: a difference over 250 ms steps once") {
  SlewedTime s;
  s.offset(0, 0);
  s.offset(4'000'000, 0);  // settled
  CHECK(s.offset(4'001'000, static_cast<std::int64_t>(SlewedTime::kMaxSlewUs)) == 20);  // at the bound: slewed
  CHECK(s.offset(4'002'000, 2'000'000) == 2'000'000);  // 2 s off: one step
  CHECK(s.steps() == 2u);
  CHECK(s.largest_step_us() == 2'000'000u - 20u);
  CHECK(s.offset(4'003'000, -2'000'000) == -2'000'000);  // back 4 s: one step
}

TEST_CASE("slewed time: a local clock that goes back gives no budget and no wrap") {
  SlewedTime s;
  s.offset(1'000'000, 0);
  s.offset(5'000'000, 0);  // settled
  CHECK(s.offset(4'900'000, 10'000) == 0);
  CHECK(s.offset(4'950'000, 10'000) == 1'000);
}

// A join let in after 400 ms: the WELCOME sample is 200 ms ahead, under the step bound. At 2 % the time was wrong for
// 10 s (review of phase 1); the settle rate is through within 1.1 s, and the time never stands still or goes back.
TEST_CASE("server time after a quick yes: settles in about a second, always forward") {
  ClockEstimator e;
  e.add(*clock_sample(0, 420'000, 440'000));  // 200 ms ahead
  SlewedTime s;
  std::uint64_t last = apply_offset(440'000, s.offset(440'000, *e.offset_us()));
  CHECK(last == 640'000);
  e.add(*clock_sample(440'000, 460'000, 480'000));  // the first PONG: offset 0
  REQUIRE(e.offset_us() == 0);
  for (std::uint64_t now = 456'000; now <= 1'560'000; now += 16'000) {
    const std::uint64_t read = apply_offset(now, s.offset(now, *e.offset_us()));
    REQUIRE(read - last >= 12'799u);  // 80 % of the frame (and a us of rounding)
    REQUIRE(read - last <= 16'000u);
    last = read;
  }
  CHECK(s.offset(1'560'000, *e.offset_us()) == 0);
  CHECK(s.steps() == 1u);
}

// The design's test: seeded round trips 180-260 ms, a PING every 250 ms, server time read every 16.667 ms for 60 s.
// Every difference of two reads is 16.667 ms +-2 % (and a us of rounding), never 0, never over 17.1 ms; +-20 % in the
// first 3 s (the settle rate). With the old
// hold a drop of the best sample stood the time still (a difference of 0) and a rise jumped it by up to half a trip.
TEST_CASE("server time from a jittery link: every frame moves evenly") {
  std::uint32_t seed = 0x5eed1234u;
  const auto next = [&seed](std::uint32_t lo, std::uint32_t hi) {
    seed = seed * 1664525u + 1013904223u;
    return lo + (seed >> 8) % (hi - lo + 1);
  };
  constexpr std::uint64_t kTrueOffset = 3'000'000'000;  // server 3000 s ahead
  ClockEstimator e;
  SlewedTime s;
  std::uint64_t next_ping = 0;
  std::uint64_t last_read = 0;
  std::uint64_t steps_at_start = 0;
  std::size_t reads = 0;
  std::uint64_t smallest = ~0ull;
  std::uint64_t largest = 0;
  for (std::uint64_t frame = 0; frame <= 60 * 60; ++frame) {
    const std::uint64_t now = 1'000'000 + frame * 1'000'000 / 60;
    while (next_ping <= now) {
      // One way each 90-130 ms: round trip 180-260 ms, the offset wrong by up to +-20 ms.
      const std::uint64_t up = next(90'000, 130'000);
      const std::uint64_t down = next(90'000, 130'000);
      const auto sample = clock_sample(next_ping, next_ping + up + kTrueOffset, next_ping + up + down);
      REQUIRE(sample.has_value());
      e.add(*sample);
      next_ping += 250'000;
    }
    const std::uint64_t read = apply_offset(now, s.offset(now, *e.offset_us()));
    if (frame == 0) {
      steps_at_start = s.steps();
    } else {
      const std::uint64_t local_gap = now - (1'000'000 + (frame - 1) * 1'000'000 / 60);
      REQUIRE(read > last_read);
      const std::uint64_t d = read - last_read;
      const std::uint64_t rate = now - 1'000'000 < SlewedTime::kSettleUs ? SlewedTime::kSettlePercent
                                                                          : SlewedTime::kRatePercent;
      CHECK(d * 100 >= local_gap * (100 - rate) - 100);
      CHECK(d * 100 <= local_gap * (100 + rate) + 100);
      if (rate == SlewedTime::kRatePercent) {
        CHECK(d <= 17'100u);
        smallest = std::min(smallest, d);
        largest = std::max(largest, d);
      }
      ++reads;
    }
    last_read = read;
  }
  CHECK(reads == 3600u);
  CHECK(s.steps() == steps_at_start);  // only the first estimate stepped
  CHECK(smallest > 0u);
  MESSAGE("frame steps of server time: " << smallest << ".." << largest << " us");
}

// fix-event-wait-log-underflow-0144: guest B's "still in its event after 18446744073710 s". An event's start was
// stamped with the server time; the best clock sample then left the window, the offset fell, and the next read was
// earlier than the stamp: (now - start) wrapped, and the 30 s "still" check fired at once. Slewed, the time runs on.
TEST_CASE("server time from a falling offset: never before a stamp taken earlier") {
  ClockEstimator e;
  e.add({200, 5'000});  // the best: offset 5 ms
  for (std::size_t i = 1; i < ClockEstimator::kWindow; ++i) e.add({900, 1'000});
  SlewedTime s;
  s.offset(1'000'000, *e.offset_us());
  const std::uint64_t client_at_start = 5'000'000;  // settled
  const std::uint64_t start = apply_offset(client_at_start, s.offset(client_at_start, *e.offset_us()));
  CHECK(start == 5'005'000);
  e.add({900, 1'000});  // the 5 ms sample leaves the window: offset 1 ms
  REQUIRE(e.offset_us() == 1'000);
  const std::uint64_t client_now = client_at_start + 2'000;  // 2 ms later on the client's clock
  CHECK(apply_offset(client_now, *e.offset_us()) < start);  // the unslewed read: before the stamp, wraps
  const std::uint64_t now = apply_offset(client_now, s.offset(client_now, *e.offset_us()));
  CHECK(now > start);
  CHECK(now - start == 1'960);  // 2 ms of client time, 40 us of it slewed off; not ~1.8e19
  // 200 ms later the slew is done (4 ms at 20 ms a second) and the time runs on at the new offset.
  CHECK(apply_offset(client_at_start + 202'000, s.offset(client_at_start + 202'000, *e.offset_us())) == 5'203'000);
}

// Near 0 a negative offset saturates at 0 instead of wrapping (the u64 never wraps).
TEST_CASE("server time near zero with a negative offset: saturates, never wraps") {
  SlewedTime s;
  CHECK(apply_offset(1'000, s.offset(1'000, -5'000)) == 0);
  CHECK(apply_offset(10'000, s.offset(10'000, -5'000)) == 5'000);
}

// review-fix-late-stamp-title-0152: the WELCOME of a held join (20 s) gives a time at most 100 ms ahead: the first PONG
// steps nothing, and no read is before an earlier one. A join not held is the plain midpoint.
TEST_CASE("welcome_sample: a held join is never far ahead, a plain one is the midpoint") {
  CHECK(welcome_sample(1'000'000, 5'020'000, 1'040'000) == clock_sample(1'000'000, 5'020'000, 1'040'000));
  CHECK_FALSE(welcome_sample(2, 5, 1).has_value());
  const auto held = welcome_sample(0, 20'020'000, 20'040'000);  // server = client, 20 ms each way
  REQUIRE(held.has_value());
  CHECK(held->round_trip_us == 20'040'000u);  // any PONG is better
  CHECK(held->offset_us == 80'000);
  ClockEstimator e;
  e.add(*held);
  SlewedTime s;
  std::uint64_t last = apply_offset(20'040'000, s.offset(20'040'000, *e.offset_us()));
  e.add(*clock_sample(20'040'000, 20'060'000, 20'080'000));
  for (std::uint64_t now = 20'080'000; now < 21'000'000; now += 16'000) {
    const std::uint64_t at = apply_offset(now, s.offset(now, *e.offset_us()));
    CHECK(at > last);
    last = at;
  }
  CHECK(s.steps() == 1u);
  CHECK(s.offset(21'000'000, *e.offset_us()) == 0);
}

// review-0144-kq: a join held for the host's answer: the WELCOME sample is half the wait ahead; the first PONG lowers
// the offset by seconds. Slewed at 2 %, that would take minutes; held, every puppet, stamp and timer would stand
// still: it steps back once instead.
TEST_CASE("server time after a held join: the first PONG steps once, then runs on") {
  ClockEstimator e;
  // HELLO at 0, the host lets us in 20 s later: WELCOME stamped 20 s + 20 ms (server = client), back at 20.04 s.
  e.add(*clock_sample(0, 20'020'000, 20'040'000));
  SlewedTime s;
  const std::uint64_t at_welcome = apply_offset(20'040'000, s.offset(20'040'000, *e.offset_us()));
  CHECK(at_welcome > 30'000'000);  // ~10 s ahead
  e.add(*clock_sample(20'040'000, 20'060'000, 20'080'000));  // the first PING/PONG: offset ~0
  CHECK(apply_offset(20'080'000, s.offset(20'080'000, *e.offset_us())) == 20'080'000);
  CHECK(apply_offset(20'090'000, s.offset(20'090'000, *e.offset_us())) == 20'090'000);
  CHECK(s.steps() == 2u);
}
