#include <doctest/doctest.h>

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

TEST_CASE("monotonic time: holds after a drop, follows again, reset forgets") {
  MonotonicTime t;
  CHECK(t.read(1000) == 1000);
  CHECK(t.read(1500) == 1500);
  CHECK(t.read(1200) == 1500);  // a read before the last one: held
  CHECK(t.read(1600) == 1600);
  t.reset();
  CHECK(t.read(10) == 10);  // a new estimate (WELCOME): may start earlier
}

// fix-event-wait-log-underflow-0144: guest B's "still in its event after 18446744073710 s". An event's start was
// stamped with the server time; the best clock sample then left the window, the offset fell, and the next read was
// earlier than the stamp: (now - start) wrapped, and the 30 s "still" check fired at once.
TEST_CASE("server time from a falling offset: never before a stamp taken earlier") {
  ClockEstimator e;
  e.add({200, 5'000});  // the best: offset 5 ms
  for (std::size_t i = 1; i < ClockEstimator::kWindow; ++i) e.add({900, 1'000});
  MonotonicTime floor;
  const std::uint64_t client_at_start = 1'000'000;
  const std::uint64_t start = floor.read(apply_offset(client_at_start, *e.offset_us()));
  CHECK(start == 1'005'000);
  e.add({900, 1'000});  // the 5 ms sample leaves the window: offset 1 ms
  REQUIRE(e.offset_us() == 1'000);
  const std::uint64_t client_now = client_at_start + 2'000;  // 2 ms later on the client's clock
  const std::uint64_t raw = apply_offset(client_now, *e.offset_us());
  CHECK(raw < start);  // the old read: before the stamp, raw - start wraps
  const std::uint64_t now = floor.read(raw);
  CHECK(now >= start);
  CHECK(now - start == 0);  // held, not ~1.8e19
  // Once the clock passes the stamp it runs on.
  CHECK(floor.read(apply_offset(client_at_start + 10'000, *e.offset_us())) == 1'011'000);
}

// review-0144-kq: a join held for the host's answer: the WELCOME sample is half the wait ahead; the first PONG lowers
// the offset by seconds. Held that long, every puppet, stamp and timer would stand still: it steps back once instead.
TEST_CASE("monotonic time: a drop over the hold bound steps back at once") {
  MonotonicTime t;
  CHECK(t.read(20'000'000) == 20'000'000);
  CHECK(t.read(20'000'000 - MonotonicTime::kMaxHoldUs) == 20'000'000);  // at the bound: held
  CHECK(t.read(10'000'000) == 10'000'000);  // 10 s back (a 20 s host wait): not held
  CHECK(t.read(10'001'000) == 10'001'000);  // and runs on from there
}

TEST_CASE("server time after a held join: the first PONG does not freeze it") {
  ClockEstimator e;
  // HELLO at 0, the host lets us in 20 s later: WELCOME stamped 20 s + 20 ms (server = client), back at 20.04 s.
  e.add(*clock_sample(0, 20'020'000, 20'040'000));
  MonotonicTime floor;
  const std::uint64_t at_welcome = floor.read(apply_offset(20'040'000, *e.offset_us()));
  CHECK(at_welcome > 30'000'000);  // ~10 s ahead
  e.add(*clock_sample(20'040'000, 20'060'000, 20'080'000));  // the first PING/PONG: offset ~0
  CHECK(floor.read(apply_offset(20'080'000, *e.offset_us())) == 20'080'000);
  CHECK(floor.read(apply_offset(20'090'000, *e.offset_us())) == 20'090'000);
}
