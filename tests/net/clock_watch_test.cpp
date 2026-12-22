// design-sync-smoothness-0152 P0: the shared clock's move counters (coop/net/clock_watch.hpp).

#include <doctest/doctest.h>

#include "coop/net/clock.hpp"
#include "coop/net/clock_watch.hpp"

using coop::net::ClockMoves;
using coop::net::ClockWatch;

TEST_CASE("clock watch: the first estimate is no move, each change counts with its size either way") {
  ClockWatch w;
  w.on_offset(std::nullopt, 5'000);
  CHECK(w.total().moves == 0);
  w.on_offset(5'000, 5'000);  // the same best sample: no move
  CHECK(w.total().moves == 0);
  w.on_offset(5'000, -40'000);
  w.on_offset(-40'000, -30'000);
  const ClockMoves m = w.take();
  CHECK(m.moves == 2);
  CHECK(m.max_move_us == 45'000);
  CHECK(w.take().moves == 0);  // taken: cleared
  CHECK(w.total().moves == 2);  // but kept in the total
}

TEST_CASE("clock watch: time that stood still counts as held, a slower one not, a long gap at most 250 ms") {
  ClockWatch w;
  w.on_read(1'000'000, 10'000'000);
  w.on_read(1'016'000, 10'016'000);  // in step
  w.on_read(1'032'000, 10'031'700);  // runs slower (a slew getting level): not held
  CHECK(w.total().held_us == 0);
  w.on_read(1'048'000, 10'031'700);  // stands still
  w.on_read(1'064'000, 10'031'700);
  CHECK(w.total().held_us == 32'000);
  w.on_read(1'064'000, 10'031'700);  // read twice at one time: nothing more
  CHECK(w.total().held_us == 32'000);
  w.on_read(2'064'000, 10'031'700);  // a second later: counted as 250 ms at most
  CHECK(w.total().held_us == 32'000 + ClockWatch::kMaxReadGapUs);
  w.restart();
  w.on_read(9'000'000, 1);  // the first read after a WELCOME: nothing to measure from
  CHECK(w.take().held_us == 32'000 + ClockWatch::kMaxReadGapUs);
}

TEST_CASE("clock watch: the slewed clock gets level after a 40 ms drop without a moment held") {
  ClockWatch w;
  coop::net::SlewedTime slew;
  for (std::uint64_t t = 0; t <= 10'000'000; t += 1'000) {
    const std::int64_t estimate = 5'000'000 - (t >= 5'000'000 ? 40'000 : 0);
    w.on_read(t, coop::net::apply_offset(t, slew.offset(t, estimate)));
  }
  CHECK(slew.offset(10'000'000, 4'960'000) == 4'960'000);
  CHECK(w.total().held_us == 0);
}
