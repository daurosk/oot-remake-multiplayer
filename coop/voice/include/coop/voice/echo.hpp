// SPDX-License-Identifier: GPL-3.0-or-later
//
// Open mic's echo cancel (design-voice-echo-cancel-0143): on speakers the
// others' voices our game plays come back into our microphone; this takes
// them out of each microphone frame before the gate and the encoder.
//
// - RefRing: the voices-only sum render adds into the game's mix (after our
//   lowpass, volume and placement gains), two channels, with a running sample
//   count. One writer (render, the mixer's thread), one reader (capture).
// - EchoCanceller (capture's thread only): finds where the played voices
//   appear in the microphone (the delay: a correlation of the two 5 ms energy
//   envelopes), and once that is steady (LOCKED) runs SpeexDSP's MDF adaptive
//   filter on each frame with the aligned reference. While SEARCHING (no
//   steady delay: headphones, or not known yet) a frame passes unchanged.
// The gate after it is unchanged and is the whole fallback while SEARCHING.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace coop::voice {

class RefRing {
 public:
  // About 2.7 s at 48 kHz: lag 600 ms + tail 200 ms + the microphone's
  // backlog (up to 250 ms) + the mixer's chunk, with room to spare.
  static constexpr std::size_t kCapacity = std::size_t{1} << 17;

  RefRing();
  // Writer: n samples of each channel (left, right) after the last.
  void push(const float* left, const float* right, int n);
  // Samples written so far (the ring's clock).
  std::uint64_t written() const { return count_.load(std::memory_order_acquire); }
  enum class Read : std::uint8_t { ok, ahead, behind };
  // Reader: samples [from, from + n) into left / right. ahead: not all of
  // them written yet; behind: some already overwritten (or about to be).
  Read read(std::uint64_t from, int n, float* left, float* right) const;

 private:
  std::unique_ptr<std::atomic<float>[]> left_, right_;
  std::atomic<std::uint64_t> count_{0};
};

// Why the canceller went back to SEARCHING (the log's words, EchoBreakName).
enum class EchoBreak : std::uint8_t { none, underrun, mic_overflow, mic_restart, moved, no_gain };
const char* EchoBreakName(EchoBreak why);

// What the canceller has done, for the log (Engine::Stats copies it).
struct EchoProbe {
  bool locked = false;
  int delay_ms = 0;                // the last lock's delay, speakers -> microphone
  std::uint64_t locks = 0;         // times it locked
  std::uint64_t drops = 0;         // times a lock fell back to SEARCHING
  EchoBreak last_drop = EchoBreak::none;
  double cancel_db_sum = 0;        // per locked frame with the others' voices in it: dB taken off (0 to 40)
  std::uint64_t cancel_frames = 0;
  std::uint32_t us_max = 0;        // the slowest frame, microseconds
  double drift_ppm = 0;            // the clock drift it follows (the microphone's against the speakers')
};

class EchoCanceller {
 public:
  enum class State : std::uint8_t { searching, locked };

  EchoCanceller();
  ~EchoCanceller();
  EchoCanceller(const EchoCanceller&) = delete;
  EchoCanceller& operator=(const EchoCanceller&) = delete;

  // Once per capture call, before its frames: mic_newest = the microphone
  // samples received so far. The first after a start or a break anchors the
  // two clocks (the newest microphone sample = the ring's count now); later
  // ones see a stream break (the microphone lost samples, the mixer stalled).
  void burst(std::uint64_t mic_newest, const RefRing& ring);
  // One 20 ms frame (kSamplesPerFrame samples) that starts at microphone
  // sample mic_count. True: out holds the cleaned frame; false: use mic as it
  // is (SEARCHING, or no reference for it).
  bool process(std::span<const std::int16_t> mic, std::uint64_t mic_count, const RefRing& ring,
               std::span<std::int16_t> out);
  // Back to SEARCHING and a new anchor at the next burst (the microphone
  // stopped, restarted or changed). A lock lost counts as a drop unless why
  // is none (the microphone closed, open mic turned off).
  void reset(EchoBreak why = EchoBreak::mic_restart);

  State state() const { return state_; }
  const EchoProbe& probe() const { return probe_; }
  // The lock's delay in samples (speakers -> microphone, from the anchor).
  std::int64_t lag() const { return lag_; }

 private:
  struct Speex;
  void drop(EchoBreak why, bool unanchor);
  void fill_ref_env(const RefRing& ring);
  RefRing::Read read_ref(std::int64_t from, int n, const RefRing& ring, float* left, float* right) const;
  void evaluate();
  void lock(int k);
  void track(std::span<const std::int16_t> mic, const float* left, const float* right, bool heard);

  State state_ = State::searching;
  EchoProbe probe_;
  // The clocks: ring time = microphone sample + offset_.
  bool anchored_ = false;
  std::int64_t offset_ = 0;
  std::uint64_t fresh_from_ = 0;   // ring samples before this are not ours: read as silence
  bool have_m0_ = false;
  std::uint64_t m0_ = 0;           // the first frame's microphone sample since the anchor
  std::uint64_t next_mic_ = 0;     // where the next frame should start
  // Envelopes: log energy of 5 ms blocks since m0_, microphone and reference.
  static constexpr int kHistory = 1024;
  std::array<float, kHistory> mic_env_{};
  std::array<float, kHistory> ref_env_{};
  std::array<bool, kHistory> ref_on_{};
  std::int64_t mic_blocks_ = 0;
  std::int64_t ref_blocks_ = 0;
  std::int64_t next_window_ = 0;   // the next window's end (blocks)
  // The search: the lag that won the last windows in a row.
  int candidate_ = 0;
  int streak_ = 0;
  int moved_ = 0;                  // LOCKED: windows in a row whose peak is far from the lock (at moved_k_)
  int moved_k_ = 0;
  int misses_ = 0;                 // LOCKED: frames in a row whose reference was not written yet
  // The lock.
  std::int64_t lag_ = 0;           // samples
  std::int64_t play_back_ = 0;     // lag_ - headroom: the reference frame's start before the microphone's
  int lock_k_ = 0;
  double gain_db_sum_ = 0;         // the "no gain" rule's 5 s of heard voices
  int gain_frames_ = 0;
  // Clock drift: the reference is read rate_ faster per microphone sample (shift_ so far since the lock).
  // The fine tracker correlates the microphone with the (resampled) reference the filter got, +-2 ms
  // around the echo's place, each second of heard voices; the peak's slope over time corrects rate_.
  static constexpr int kTrackSpan = 96;
  static constexpr int kPlayHistory = 4096;
  double rate_ = 0;
  double shift_ = 0;
  std::array<float, kPlayHistory> play_hist_{};
  std::int64_t play_count_ = 0;
  std::array<double, 2 * kTrackSpan + 1> acc_{};
  int track_frames_ = 0;
  double track_at_sum_ = 0;
  std::array<double, 8> point_t_{};
  std::array<double, 8> point_tau_{};
  int points_ = 0;
  std::unique_ptr<Speex> speex_;
};

}  // namespace coop::voice
