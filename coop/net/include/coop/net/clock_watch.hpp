#pragma once

// design-sync-smoothness-0152 P0: how the shared clock moved (design C1), for the game's "coop: smooth: 30 s" line
// (lichii/hook/coop_smooth_stats.h) and tools/coop_test --profile. Pure counters on numbers, no sockets: tested in
// tests/net/clock_watch_test.cpp. The client tells it every change of the estimator's offset (a better PONG sample,
// or the best one leaving the window: ClockEstimator) and every server_now_us() read with the time it handed out. Held
// = the time handed out stood still while the client's own ran on, as it did after each drop before P1; a clock that
// only runs slower to get level (SlewedTime) is not held, so the count means the same before and after P1.

#include <algorithm>
#include <cstdint>
#include <optional>

namespace coop::net {

struct ClockMoves {
  std::uint32_t moves = 0;        // times the estimate's offset changed
  std::uint64_t max_move_us = 0;  // the largest change, either way
  std::uint64_t held_us = 0;      // client time the shared time stood still

  ClockMoves& operator+=(const ClockMoves& o) {
    moves += o.moves;
    max_move_us = std::max(max_move_us, o.max_move_us);
    held_us += o.held_us;
    return *this;
  }
};

class ClockWatch {
 public:
  // A read after a longer gap counts at most this as held.
  static constexpr std::uint64_t kMaxReadGapUs = 250'000;

  // The estimator's offset before and after a sample was added. The first estimate (none before) is no move.
  void on_offset(std::optional<std::int64_t> before, std::optional<std::int64_t> after) {
    if (!before || !after || *before == *after) return;
    const std::uint64_t move = *after > *before ? static_cast<std::uint64_t>(*after) - static_cast<std::uint64_t>(*before)
                                                : static_cast<std::uint64_t>(*before) - static_cast<std::uint64_t>(*after);
    ++since_.moves;
    since_.max_move_us = std::max(since_.max_move_us, move);
  }
  // One read of the shared time: the client's own time, and what was handed out.
  void on_read(std::uint64_t client_us, std::uint64_t shown_us) {
    if (have_read_ && shown_us <= last_shown_us_ && client_us > last_read_us_) {
      since_.held_us += std::min(client_us - last_read_us_, kMaxReadGapUs);
    }
    have_read_ = true;
    last_read_us_ = client_us;
    last_shown_us_ = shown_us;
  }
  // A new estimate (WELCOME): the next read starts afresh.
  void restart() { have_read_ = false; }

  // What came since the last take(), and clears it.
  ClockMoves take() {
    const ClockMoves out = since_;
    total_ += since_;
    since_ = {};
    return out;
  }
  // Everything so far.
  ClockMoves total() const {
    ClockMoves t = total_;
    t += since_;
    return t;
  }

 private:
  ClockMoves since_;
  ClockMoves total_;
  bool have_read_ = false;
  std::uint64_t last_read_us_ = 0;
  std::uint64_t last_shown_us_ = 0;
};

}  // namespace coop::net
