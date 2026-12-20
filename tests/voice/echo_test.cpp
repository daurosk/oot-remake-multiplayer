// SPDX-License-Identifier: GPL-3.0-or-later
//
// Open mic's echo cancel (design-voice-echo-cancel-0143 phase 1): the
// design's bars, on the phase 0 rig's speech, room and clock. The canceller
// is driven as capture drives it (bursts of a game frame, the mixer's 5 ms
// blocks into the ring), and the Engine through the rig.
#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "coop/voice/echo.hpp"
#include "coop/voice/engine.hpp"
#include "voice/echo_rig.hpp"

#include <speex/speex_echo.h>

using coop::voice::EchoBreak;
using coop::voice::EchoCanceller;
using coop::voice::RefRing;
using echo_rig::kBlock;
using echo_rig::kRate;
using echo_rig::kSamplesPerFrame;

namespace {

constexpr std::size_t S(double seconds) { return static_cast<std::size_t>(seconds * kRate); }

// What the speakers play (the ring's input) and what the microphone hears.
struct Feed {
  std::vector<float> left, right;
  std::vector<float> echo, near;
  std::vector<std::int16_t> mic;
};

// The far voice (mono speech) placed by pan(t) -> (left gain, right gain).
using Pan = std::function<std::pair<float, float>(std::size_t)>;

Feed far_feed(double seconds, std::uint64_t seed, double far_dbfs = -20, const echo_rig::Talk& talk = {},
              const Pan& pan = {}) {
  Feed f;
  const std::size_t n = S(seconds) / kSamplesPerFrame * kSamplesPerFrame;
  const std::vector<float> far = echo_rig::speech(seed * 3 + 1, n, far_dbfs, talk);
  f.left.resize(n);
  f.right.resize(n);
  for (std::size_t i = 0; i < n; ++i) {
    const auto [gl, gr] = pan ? pan(i) : std::pair<float, float>{0.8f, 0.55f};
    f.left[i] = far[i] * gl;
    f.right[i] = far[i] * gr;
  }
  f.echo.assign(n, 0.0f);
  f.near.assign(n, 0.0f);
  return f;
}

std::vector<float> echo_of(const Feed& f, const echo_rig::Room& room) {
  std::vector<bool> played(f.left.size());
  for (std::size_t i = 0; i < played.size(); ++i) played[i] = f.left[i] != 0.0f || f.right[i] != 0.0f;
  return echo_rig::room_echo(room, f.left, f.right, played);
}

void add_near(Feed& f, std::uint64_t seed, double dbfs, const echo_rig::Talk& talk) {
  f.near = echo_rig::speech(seed * 3 + 2, f.left.size(), dbfs, talk);
}

void make_mic(Feed& f, std::uint64_t seed, double noise_dbfs = -70) {
  echo_rig::Rng noise(seed * 3 + 3);
  const double nl = echo_rig::db_to_lin(noise_dbfs);
  f.mic.resize(f.left.size());
  for (std::size_t i = 0; i < f.mic.size(); ++i) {
    f.mic[i] = echo_rig::to_pcm(static_cast<float>(f.echo[i] + f.near[i] + noise.gauss() * nl));
  }
}

struct Drive {
  std::size_t burst = 800;                       // samples a game frame (60 fps)
  std::pair<std::size_t, std::size_t> render_off{0, 0};  // the mixer stalled: no ring writes then
  std::pair<std::size_t, std::size_t> mic_lost{0, 0};    // the microphone's ring dropped these samples
  double ring_ppm = 0;  // the mixer's clock: render writes (1 + ppm) samples per microphone sample (the room's drift)
  std::function<void(std::size_t, EchoCanceller&)> at_block;  // called every 5 ms (before the burst)
  bool reference = false;  // after each frame, time the bare filter (Speex MDF, the canceller's) on the same frame
};

// The cost test's yardstick: the Speex MDF the canceller runs (10 ms frames, 100 ms tail, stereo reference,
// 48 kHz), alone. Timed right after each canceller frame on the same frame, it shares that moment's CPU (clock,
// load, another process), so cost / reference is the canceller's own work, not the machine's.
class BareFilter {
 public:
  BareFilter() : state_(speex_echo_state_init_mc(480, 4800, 1, 2)) {
    int rate = 48000;
    speex_echo_ctl(state_, SPEEX_ECHO_SET_SAMPLING_RATE, &rate);
  }
  ~BareFilter() { speex_echo_state_destroy(state_); }
  BareFilter(const BareFilter&) = delete;
  BareFilter& operator=(const BareFilter&) = delete;
  // One 20 ms frame (two MDF frames); the microseconds it took.
  double frame(const std::int16_t* mic, const std::int16_t* play) {
    std::array<std::int16_t, kSamplesPerFrame> out{};
    const auto t0 = std::chrono::steady_clock::now();
    speex_echo_cancellation(state_, mic, play, out.data());
    speex_echo_cancellation(state_, mic + 480, play + 2 * 480, out.data() + 480);
    return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
  }

 private:
  SpeexEchoState* state_;
};

struct Result {
  std::vector<std::int16_t> out;   // by the microphone's own index (lost samples: 0)
  std::vector<bool> cleaned;       // per 20 ms frame of out (by frame start / kSamplesPerFrame)
  std::vector<bool> locked;        // the state after each frame
  std::vector<double> frame_us;    // per frame while LOCKED
  std::vector<double> search_us;   // per frame while SEARCHING
  std::vector<double> burst_us;    // per burst (all its frames)
  std::vector<double> ref_us;      // Drive::reference: the bare filter on each frame_us frame (same index)
  std::vector<double> ref_search_us;  // ... on each search_us frame
  std::vector<double> ref_burst_us;   // ... on each burst's frames (burst_us leaves these out)
  coop::voice::EchoProbe probe;
  std::vector<std::pair<std::size_t, EchoBreak>> drops;  // where (sample) and why
  std::vector<std::size_t> locks;  // where it locked
};

Result run(const Feed& f, const Drive& d = {}) {
  RefRing ring;
  EchoCanceller c;
  Result r;
  std::optional<BareFilter> bare;
  if (d.reference) bare.emplace();
  std::array<std::int16_t, 2 * kSamplesPerFrame> play{};
  const std::size_t n = f.mic.size();
  r.out.assign(n, 0);
  r.cleaned.assign(n / kSamplesPerFrame + 1, false);
  r.locked.assign(n / kSamplesPerFrame + 1, false);
  std::vector<std::int16_t> pending;
  std::vector<std::size_t> pending_at;  // each pending sample's index in f.mic
  std::uint64_t delivered = 0;
  std::size_t captured = 0, next_burst = d.burst, pushed = 0;
  std::uint64_t locks = 0, drops = 0;
  std::array<std::int16_t, kSamplesPerFrame> out{};
  for (std::size_t t = 0; t + kBlock <= n; t += kBlock) {
    if (d.ring_ppm != 0) {  // the speakers' samples played by the microphone's sample t + kBlock
      const auto due = std::min(n, static_cast<std::size_t>(static_cast<double>(t + kBlock) * (1.0 + d.ring_ppm * 1e-6)));
      if (due > pushed) ring.push(&f.left[pushed], &f.right[pushed], static_cast<int>(due - pushed));
      pushed = std::max(pushed, due);
    } else if (!(t >= d.render_off.first && t < d.render_off.second)) {
      ring.push(&f.left[t], &f.right[t], kBlock);
    }
    if (d.at_block) d.at_block(t, c);
    if (t + kBlock < next_burst) continue;
    next_burst += d.burst;
    for (; captured < t + kBlock; ++captured) {
      if (captured >= d.mic_lost.first && captured < d.mic_lost.second) continue;
      pending.push_back(f.mic[captured]);
      pending_at.push_back(captured);
      ++delivered;
    }
    const auto b0 = std::chrono::steady_clock::now();
    double ref_burst = 0, burst_skip = 0;
    c.burst(delivered, ring);
    std::size_t at = 0;
    while (pending.size() - at >= static_cast<std::size_t>(kSamplesPerFrame)) {
      const std::span<const std::int16_t> frame(pending.data() + at, kSamplesPerFrame);
      const std::uint64_t count = delivered - (pending.size() - at);
      const bool was_locked = c.state() == EchoCanceller::State::locked;
      const auto f0 = std::chrono::steady_clock::now();
      const bool ok = c.process(frame, count, ring, out);
      const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - f0).count();
      (was_locked && ok ? r.frame_us : r.search_us).push_back(us);
      if (bare) {
        const auto p0 = std::chrono::steady_clock::now();
        for (int i = 0; i < kSamplesPerFrame; ++i) {
          const std::size_t s = pending_at[at + static_cast<std::size_t>(i)];
          play[2 * static_cast<std::size_t>(i)] = static_cast<std::int16_t>(std::lround(std::clamp(f.left[s], -1.0f, 1.0f) * 32767.0f));
          play[2 * static_cast<std::size_t>(i) + 1] = static_cast<std::int16_t>(std::lround(std::clamp(f.right[s], -1.0f, 1.0f) * 32767.0f));
        }
        const double ref = bare->frame(frame.data(), play.data());
        (was_locked && ok ? r.ref_us : r.ref_search_us).push_back(ref);
        ref_burst += ref;
        // The whole reference step (play built, filter run) is left out of the burst's time.
        burst_skip += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - p0).count();
      }
      const std::size_t start = pending_at[at];
      for (int i = 0; i < kSamplesPerFrame; ++i) {
        r.out[pending_at[at + static_cast<std::size_t>(i)]] = ok ? out[static_cast<std::size_t>(i)] : frame[static_cast<std::size_t>(i)];
      }
      r.cleaned[start / kSamplesPerFrame] = ok;
      r.locked[start / kSamplesPerFrame] = c.state() == EchoCanceller::State::locked;
      if (c.probe().locks != locks) r.locks.push_back(start);
      if (c.probe().drops != drops) r.drops.emplace_back(start, c.probe().last_drop);
      locks = c.probe().locks;
      drops = c.probe().drops;
      at += kSamplesPerFrame;
    }
    r.burst_us.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - b0).count() - burst_skip);
    if (bare) r.ref_burst_us.push_back(ref_burst);
    pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(at));
    pending_at.erase(pending_at.begin(), pending_at.begin() + static_cast<std::ptrdiff_t>(at));
  }
  r.probe = c.probe();
  return r;
}

// dB the canceller took off the echo over [from, to): the frames where the
// echo is heard (above -50 dBFS), mic (echo + noise) against out.
double cancelled_db(const Feed& f, const Result& r, double from_s, double to_s) {
  double in = 0, left = 0;
  const std::size_t to = std::min(S(to_s), f.mic.size()) / kSamplesPerFrame * kSamplesPerFrame;
  for (std::size_t s = S(from_s) / kSamplesPerFrame * kSamplesPerFrame; s + kSamplesPerFrame <= to; s += kSamplesPerFrame) {
    const double e = echo_rig::rms(f.echo, s, s + kSamplesPerFrame);
    if (e < 0.00316) continue;
    for (std::size_t i = s; i < s + kSamplesPerFrame; ++i) {
      const double near = f.near[i] * 32767.0;
      const double echo_in = f.mic[i] - near;
      const double echo_out = r.out[i] - near;
      in += echo_in * echo_in;
      left += echo_out * echo_out;
    }
  }
  return in > 0 ? 10.0 * std::log10(in / std::max(left, 1.0)) : 0.0;
}

// The near voice in out over [from, to) (frames where it talks): its gain in
// out (dB, by projection), the correlation of out with it, and what is left
// once it is taken out, in dB under the echo that was there.
struct NearKept {
  double gain_db = 0, corr = 0, echo_down_db = 0;
};
NearKept near_kept(const Feed& f, const Result& r, double from_s, double to_s) {
  double nn = 0, on = 0, oo = 0, ee = 0;
  std::vector<std::size_t> at;
  const std::size_t to = std::min(S(to_s), f.mic.size()) / kSamplesPerFrame * kSamplesPerFrame;
  for (std::size_t s = S(from_s) / kSamplesPerFrame * kSamplesPerFrame; s + kSamplesPerFrame <= to; s += kSamplesPerFrame) {
    if (echo_rig::rms(f.near, s, s + kSamplesPerFrame) < 0.00316) continue;
    for (std::size_t i = s; i < s + kSamplesPerFrame; ++i) {
      const double nv = f.near[i] * 32767.0, ov = r.out[i];
      nn += nv * nv;
      on += ov * nv;
      oo += ov * ov;
      ee += static_cast<double>(f.echo[i]) * f.echo[i] * 32767.0 * 32767.0;
      at.push_back(i);
    }
  }
  NearKept k;
  if (nn <= 0) return k;
  const double g = on / nn;
  k.gain_db = 20.0 * std::log10(std::max(g, 1e-9));
  k.corr = on / std::sqrt(nn * std::max(oo, 1e-9));
  double rest = 0;
  for (std::size_t i : at) {
    const double v = r.out[i] - g * f.near[i] * 32767.0;
    rest += v * v;
  }
  k.echo_down_db = ee > 0 ? 10.0 * std::log10(ee / std::max(rest, 1.0)) : 0.0;
  return k;
}

echo_rig::Room room_at(double delay_ms, double echo_dbfs = -25, std::uint64_t seed = 7) {
  echo_rig::Room room;
  room.delay_ms = delay_ms;
  room.echo_dbfs = echo_dbfs;
  room.seed = seed;
  return room;
}

double median(std::vector<double> v) {
  if (v.empty()) return 0;
  std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
  return v[v.size() / 2];
}

std::size_t first_lock_frames(const Result& r) {
  for (std::size_t i = 0; i < r.locked.size(); ++i) {
    if (r.locked[i]) return i;
  }
  return r.locked.size();
}

}  // namespace

// Bar 1: echo only at -25 dBFS: from 3 s after the far voice starts, the
// echo is >= 20 dB down.
TEST_CASE("echo cancel: echo only, -25 dBFS, 30/120/300 ms: 20 dB down after 3 s") {
  for (const double delay : {30.0, 120.0, 300.0}) {
    CAPTURE(delay);
    Feed f = far_feed(14, 11);
    f.echo = echo_of(f, room_at(delay));
    make_mic(f, 11);
    const Result r = run(f);
    const double db = cancelled_db(f, r, 3.5, 14);
    MESSAGE("delay " << delay << " ms: locked at " << first_lock_frames(r) * 20 << " ms, lag " << r.probe.delay_ms
                     << " ms, cancelled " << db << " dB, drops " << r.probe.drops);
    CHECK(r.probe.locks >= 1);
    CHECK(r.probe.drops == 0);
    CHECK(db >= 20.0);
    CHECK(std::abs(r.probe.drift_ppm) <= 5.0);  // no drift: none followed
  }
}

// Bar 2: headphones (a silent echo path), near speech over the far voice for
// 60 s: never locked, every frame passed as it came.
TEST_CASE("echo cancel: headphones: never locks, frames unchanged for 60 s") {
  for (const std::uint64_t seed : {21ull, 22ull, 23ull}) {
    CAPTURE(seed);
    Feed f = far_feed(60, seed);
    add_near(f, seed, -25, echo_rig::Talk{1.0, 1.3, 1.9});
    make_mic(f, seed);
    const Result r = run(f);
    CHECK(r.probe.locks == 0);
    CHECK(std::equal(r.out.begin(), r.out.end(), f.mic.begin()));
  }
}

// Bar 3: the near voice alone after convergence: within 1 dB, correlation >= 0.98.
TEST_CASE("echo cancel: near speech kept after convergence") {
  // The far voice for 8 s (lock, converge), then only us.
  echo_rig::Talk far_talk{0.5, 1.6, 0.8};
  Feed f = far_feed(16, 31, -20, far_talk);
  for (std::size_t i = S(8); i < f.left.size(); ++i) f.left[i] = f.right[i] = 0.0f;
  f.echo = echo_of(f, room_at(120));
  add_near(f, 31, -25, echo_rig::Talk{9.0, 1.6, 0.6});
  make_mic(f, 31);
  const Result r = run(f);
  const NearKept k = near_kept(f, r, 9.5, 16);
  MESSAGE("near alone: gain " << k.gain_db << " dB, correlation " << k.corr << ", locked " << r.probe.locked);
  CHECK(r.probe.locks >= 1);
  CHECK(std::abs(k.gain_db) <= 1.0);
  CHECK(k.corr >= 0.98);
}

// Bar 4: double talk (near -25, echo -25): the near voice kept, the echo still
// >= 10 dB down, and no divergence (bar 1 again 1 s after).
TEST_CASE("echo cancel: double talk keeps the near voice and does not diverge") {
  Feed f = far_feed(20, 41);
  f.echo = echo_of(f, room_at(120));
  add_near(f, 41, -25, echo_rig::Talk{6.0, 1.2, 100.0});  // one 1.2 s phrase at 6 s ...
  for (std::size_t i = S(7.2); i < f.near.size(); ++i) f.near[i] = 0.0f;
  make_mic(f, 41);
  const Result r = run(f);
  const NearKept k = near_kept(f, r, 6.0, 7.2);
  const double after = cancelled_db(f, r, 8.2, 20);
  MESSAGE("double talk: near gain " << k.gain_db << " dB, correlation " << k.corr << ", echo down " << k.echo_down_db
                                    << " dB; after: " << after << " dB");
  CHECK(std::abs(k.gain_db) <= 1.0);
  CHECK(k.echo_down_db >= 10.0);
  CHECK(after >= 20.0);
  CHECK(r.probe.drops == 0);
}

// Bar 5: the device changes (120 -> 260 ms, another room): SEARCHING within
// 4 s, bar 1 again within 4 s more; the raw frame while searching.
TEST_CASE("echo cancel: device change: searching within 4 s, cancelling again 4 s later") {
  Feed f = far_feed(24, 51);
  const std::vector<float> a = echo_of(f, room_at(120, -25, 7));
  const std::vector<float> b = echo_of(f, room_at(260, -25, 8));
  const std::size_t jump = S(8);
  for (std::size_t i = 0; i < f.echo.size(); ++i) f.echo[i] = i < jump ? a[i] : b[i];
  make_mic(f, 51);
  const Result r = run(f);
  REQUIRE(r.locks.size() >= 2);
  REQUIRE_FALSE(r.drops.empty());
  const double searching_s = static_cast<double>(r.drops.front().first - jump) / kRate;
  const double relock_s = static_cast<double>(r.locks[1] - r.drops.front().first) / kRate;
  const double after = cancelled_db(f, r, static_cast<double>(r.drops.front().first) / kRate + 4.0, 24);
  MESSAGE("device change: searching after " << searching_s << " s (" << coop::voice::EchoBreakName(r.drops.front().second)
                                            << "), locked again " << relock_s << " s later at " << r.probe.delay_ms
                                            << " ms, then " << after << " dB");
  CHECK(searching_s <= 4.0);
  CHECK(relock_s <= 4.0);
  CHECK(after >= 20.0);
  // Searching: the frame as it came.
  for (std::size_t s = r.drops.front().first; s < r.locks[1]; s += kSamplesPerFrame) {
    if (!r.cleaned[s / kSamplesPerFrame]) CHECK(r.out[s] == f.mic[s]);
  }
}

// Bar 6: breaks: a 400 ms microphone gap (its ring overflowed) and the mixer
// stopped for 1 s: SEARCHING, no stale reference, bar 1 again after.
TEST_CASE("echo cancel: breaks: microphone overflow and mixer underrun") {
  {
    Feed f = far_feed(20, 61);
    f.echo = echo_of(f, room_at(120));
    make_mic(f, 61);
    Drive d;
    d.mic_lost = {S(8), S(8.4)};
    const Result r = run(f, d);
    REQUIRE_FALSE(r.drops.empty());
    CHECK(r.drops.front().second == EchoBreak::mic_overflow);
    CHECK(r.locks.size() >= 2);
    const double after = cancelled_db(f, r, 13, 20);
    MESSAGE("mic overflow: relocks " << r.locks.size() - 1 << ", then " << after << " dB");
    CHECK(after >= 20.0);
  }
  {
    Feed f = far_feed(20, 62);
    // The mixer stalls: nothing played then, and nothing written to the ring.
    for (std::size_t i = S(8); i < S(9); ++i) f.left[i] = f.right[i] = 0.0f;
    f.echo = echo_of(f, room_at(120));
    make_mic(f, 62);
    Drive d;
    d.render_off = {S(8), S(9)};
    const Result r = run(f, d);
    REQUIRE_FALSE(r.drops.empty());
    CHECK(r.drops.front().second == EchoBreak::underrun);
    CHECK(r.locks.size() >= 2);
    const double after = cancelled_db(f, r, 14, 20);
    MESSAGE("underrun: relocks " << r.locks.size() - 1 << ", then " << after << " dB");
    CHECK(after >= 20.0);
  }
}

// Bar 7: the microphone's clock 100 ppm off the speakers': >= 10 dB down held
// for 120 s (relocks allowed, counted).
TEST_CASE("echo cancel: clock drift 100 ppm held for 120 s") {
  for (const double ppm : {100.0, -100.0, 30.0}) {
    CAPTURE(ppm);
    Feed f = far_feed(126, 71);
    echo_rig::Room room = room_at(120);
    room.drift_ppm = ppm;
    f.echo = echo_of(f, room);
    make_mic(f, 71);
    const Result r = run(f);
    double worst = 1e9, sum = 0;
    int windows = 0;
    for (double s = 6; s + 10 <= 126; s += 10, ++windows) {
      const double db = cancelled_db(f, r, s, s + 10);
      worst = std::min(worst, db);
      sum += db;
    }
    MESSAGE("drift " << ppm << " ppm: worst 10 s " << worst << " dB, mean " << sum / windows << " dB, followed "
                     << r.probe.drift_ppm << " ppm, relocks " << r.probe.drops);
    CHECK(worst >= 10.0);
    CHECK(std::abs(r.probe.drift_ppm - ppm) <= 10.0);
  }
}

// Bar 7 over a long session: the two clocks really apart (the mixer writes the
// ring at the speakers' rate, the microphone delivers at its own), 250 ppm for
// 300 s = 75 ms. The drift followed moves the anchor with it: no clock break and
// no "moved" once it holds (before: a relock when the skew passed 60 ms).
TEST_CASE("echo cancel: clock drift 250 ppm, both clocks apart for 300 s: held") {
  Feed f = far_feed(300, 73);
  echo_rig::Room room = room_at(120);
  room.drift_ppm = 250;
  f.echo = echo_of(f, room);
  make_mic(f, 73);
  Drive d;
  d.ring_ppm = 250;
  const Result r = run(f, d);
  double worst = 1e9;
  for (double s = 60; s + 10 <= 300; s += 10) worst = std::min(worst, cancelled_db(f, r, s, s + 10));
  std::size_t late = 0;
  for (const auto& [at, why] : r.drops) {
    if (at >= S(60)) ++late;
    MESSAGE("drop at " << at / static_cast<double>(kRate) << " s: " << std::string(EchoBreakName(why)));
  }
  MESSAGE("250 ppm 300 s: worst 10 s from 60 s " << worst << " dB, followed " << r.probe.drift_ppm << " ppm, drops "
                                                 << r.probe.drops << " (" << late << " after 60 s)");
  CHECK(late == 0);
  CHECK(worst >= 10.0);
  CHECK(std::abs(r.probe.drift_ppm - 250) <= 10.0);
}

// Bar 8: the voice's volume ramps 0.2 -> 1.0 (bar 1 holds), and it sweeps
// from hard left to hard right in 10 s. Measured: the filter re-learns the
// right channel's path while it grows (14-20 dB during the sweep, a stated
// limit: the gate takes the rest), then bar 1 holds again.
TEST_CASE("echo cancel: volume ramp, and a pan sweep") {
  auto sweep = [](bool pan, bool vol) {
    return Pan([=](std::size_t i) {
      const double t = std::clamp((static_cast<double>(i) / kRate - 4.0) / 10.0, 0.0, 1.0);  // 4 s to 14 s
      const double angle = pan ? t * 1.5707963 : 0.6;
      const double volume = vol ? 0.2 + 0.8 * t : 1.0;
      return std::pair<float, float>{static_cast<float>(std::cos(angle) * volume), static_cast<float>(std::sin(angle) * volume)};
    });
  };
  {
    Feed f = far_feed(16, 81, -20, {}, sweep(false, true));
    f.echo = echo_of(f, room_at(120));
    make_mic(f, 81);
    const Result r = run(f);
    const double db = cancelled_db(f, r, 3.5, 16);
    MESSAGE("volume ramp: " << db << " dB, drops " << r.probe.drops);
    CHECK(db >= 20.0);
    CHECK(r.probe.drops == 0);
  }
  {
    Feed f = far_feed(20, 81, -20, {}, sweep(true, true));
    f.echo = echo_of(f, room_at(120));
    make_mic(f, 81);
    const Result r = run(f);
    const double during = cancelled_db(f, r, 4, 14);
    const double after = cancelled_db(f, r, 16, 20);
    MESSAGE("pan sweep and volume ramp: " << during << " dB during, " << after << " dB from 2 s after, drops " << r.probe.drops);
    CHECK(during >= 12.0);
    CHECK(after >= 20.0);
    CHECK(r.probe.drops == 0);
  }
}

// The Engine end to end: open mic on speakers sends next to none of the echo
// once locked (the baseline sends 0.8 to 0.96 of it at -25 dBFS).
TEST_CASE("echo cancel: Engine on speakers sends <= 2% of the heard frames once locked") {
  for (const double delay : {30.0, 120.0, 300.0}) {
    CAPTURE(delay);
    echo_rig::Case c;
    c.room.delay_ms = delay;
    c.room.echo_dbfs = -25;
    c.echo_cancel = true;
    c.seconds = 20;
    c.stats_from_s = 5;
    const echo_rig::Run r = echo_rig::run(c);
    const auto heard = r.stats.echo_frames - r.stats_from.echo_frames;
    const auto sent = r.stats.echo_sent - r.stats_from.echo_sent;
    const double fraction = heard > 0 ? static_cast<double>(sent) / static_cast<double>(heard) : 1.0;
    MESSAGE("delay " << delay << " ms: sent " << sent << " of " << heard << " heard (" << fraction << "), locked "
                     << r.stats.echo_locked << " at " << r.stats.echo_delay_ms << " ms, "
                     << (r.stats.echo_cancel_frames > 0 ? r.stats.echo_cancel_db_sum / static_cast<double>(r.stats.echo_cancel_frames) : 0.0)
                     << " dB avg, " << r.stats.echo_us_max << " us max");
    CHECK(r.stats.echo_locked);
    CHECK(r.stats.echo_locks == 1);
    CHECK(fraction <= 0.02);
  }
}

// Bar 9: push to talk, and open mic with echo_cancel off: what the encoder
// gets is the microphone's frames as they came (as before the canceller).
TEST_CASE("echo cancel: push to talk and echo_cancel off send the raw frames") {
  auto frames_of = [](const std::vector<std::int16_t>& pcm) {
    std::set<std::vector<std::int16_t>> s;
    for (std::size_t i = 0; i + kSamplesPerFrame <= pcm.size(); i += kSamplesPerFrame) {
      s.emplace(pcm.begin() + static_cast<std::ptrdiff_t>(i), pcm.begin() + static_cast<std::ptrdiff_t>(i + kSamplesPerFrame));
    }
    return s;
  };
  auto all_raw = [&](const echo_rig::Run& r) {
    const auto mic = frames_of(r.mic);
    for (std::size_t i = 0; i + kSamplesPerFrame <= r.sent.size(); i += kSamplesPerFrame) {
      const std::vector<std::int16_t> f(r.sent.begin() + static_cast<std::ptrdiff_t>(i),
                                        r.sent.begin() + static_cast<std::ptrdiff_t>(i + kSamplesPerFrame));
      if (mic.count(f) == 0) return false;
    }
    return true;
  };
  echo_rig::Case ptt;
  ptt.room.echo_dbfs = -25;
  ptt.mode = coop::voice::Mode::push_to_talk;
  ptt.key_held = true;
  ptt.echo_cancel = true;
  const echo_rig::Run a = echo_rig::run(ptt);
  ptt.echo_cancel = false;
  const echo_rig::Run b = echo_rig::run(ptt);
  CHECK(a.sent.size() > 0);
  CHECK(a.sent == b.sent);
  CHECK(all_raw(a));
  CHECK(a.stats.echo_locks == 0);
  echo_rig::Case off;
  off.room.echo_dbfs = -25;
  off.seconds = 20;
  off.echo_cancel = false;
  const echo_rig::Run c = echo_rig::run(off);
  CHECK(c.sent.size() > 0);
  CHECK(all_raw(c));
  CHECK(c.stats.echo_locks == 0);
}

// Bar 2 through the Engine: headphones with open mic and the canceller on.
TEST_CASE("echo cancel: Engine on headphones sends the raw frames") {
  echo_rig::Case c;
  c.echo = false;
  c.near_dbfs = -25;
  c.seconds = 30;
  c.echo_cancel = true;
  const echo_rig::Run r = echo_rig::run(c);
  CHECK(r.sent.size() > 0);
  for (std::size_t i = 0; i + kSamplesPerFrame <= r.sent.size(); i += kSamplesPerFrame) {
    bool found = false;
    for (std::size_t m = 0; m + kSamplesPerFrame <= r.mic.size() && !found; m += kSamplesPerFrame) {
      found = std::equal(r.sent.begin() + static_cast<std::ptrdiff_t>(i), r.sent.begin() + static_cast<std::ptrdiff_t>(i + kSamplesPerFrame),
                         r.mic.begin() + static_cast<std::ptrdiff_t>(m));
    }
    CHECK(found);
  }
  CHECK(r.stats.echo_locks == 0);
}

// Bar 10: the cost per 20 ms frame on the game thread. The design's bars (LOCKED median 500 us, a 12-frame
// burst 6 ms, SEARCHING median 20 us) are wall clock on the owner's PC; a shared CI runner is 2x slower and
// loses the CPU to other jobs, so wall clock cannot be the check. The check is the cost against the bare
// Speex filter timed on the same frame right after it (BareFilter): the same CPU at the same moment, so the
// ratio is the canceller's own work. 5 runs of the same deterministic input; each frame and each burst counts
// at its quietest run (a slow code path is slow in every run; a stall is not). Measured (review r2: MSVC with 10
// copies + a build at once, gcc 13 idle): LOCKED x1.21-1.24, burst p75 x1.25-1.31; the old modulo-indexed track()
// was LOCKED x1.44-1.52 (gcc x1.93), burst p75 x1.47-1.56 (gcc x1.93-2.03). The bars sit between: LOCKED x1.35
// (~250 us on the dev PC, inside the design's 500 us), burst p75 x1.38.
// Wall clock is printed for the owner. The bars only in an optimized build without sanitizers.
TEST_CASE("echo cancel: cost per frame") {
  Feed f = far_feed(16, 91);
  f.echo = echo_of(f, room_at(120));
  make_mic(f, 91);
  Drive d;
  d.burst = 12 * kSamplesPerFrame;  // a game hitch: 12 frames in one call
  d.reference = true;
  constexpr int kRuns = 5;
  std::vector<Result> runs;
  for (int k = 0; k < kRuns; ++k) runs.push_back(run(f, d));
  const Result& r0 = runs.front();
  CHECK(r0.frame_us.size() > 100);
  // The input is deterministic: every run has the same frames in the same states.
  for (const Result& r : runs) {
    REQUIRE(r.frame_us.size() == r0.frame_us.size());
    REQUIRE(r.search_us.size() == r0.search_us.size());
    REQUIRE(r.burst_us.size() == r0.burst_us.size());
  }
  auto fastest = [&](std::vector<double> Result::*v) {
    std::vector<double> m = runs.front().*v;
    for (const Result& r : runs) {
      for (std::size_t i = 0; i < m.size(); ++i) m[i] = std::min(m[i], (r.*v)[i]);
    }
    return m;
  };
  // The ratio of one run (the canceller and the filter at the same moment), from the run where that frame or
  // burst was quietest (least canceller + filter time). Each side's fastest run taken apart paired a quiet canceller
  // run with another run's quiet filter: under load a 4 ms burst is rarely quiet in all 5 runs, and that alone
  // read x2.4 (review r2, 10 copies at once). The least ratio would lean low (a stalled filter reads cheap).
  auto quietest_x = [&](std::vector<double> Result::*v, std::vector<double> Result::*ref) {
    std::vector<double> m;
    for (std::size_t i = 0; i < (runs.front().*v).size(); ++i) {
      const Result* q = nullptr;
      for (const Result& r : runs) {
        if ((r.*ref)[i] > 0 && (!q || (r.*v)[i] + (r.*ref)[i] < (q->*v)[i] + (q->*ref)[i])) q = &r;
      }
      if (q) m.push_back((q->*v)[i] / std::max((q->*ref)[i], 1e-3));
    }
    return m;
  };
  const auto frame = fastest(&Result::frame_us), ref = fastest(&Result::ref_us);
  const auto search = fastest(&Result::search_us), burst = fastest(&Result::burst_us);
  const auto locked_x = quietest_x(&Result::frame_us, &Result::ref_us);
  const auto search_x = quietest_x(&Result::search_us, &Result::ref_search_us);
  const auto bursts_x = quietest_x(&Result::burst_us, &Result::ref_burst_us);
  const double burst_max = burst.empty() ? 0 : *std::max_element(burst.begin(), burst.end());
  // The burst bar is on the upper quartile of the bursts: a slow burst path runs in every burst, while the
  // single worst burst is the one a loaded runner hit in all 5 runs (max x1.9 under load, p75 <= x1.31).
  std::vector<double> bx = bursts_x;
  std::sort(bx.begin(), bx.end());
  const double burst_x = bx.empty() ? 0 : bx.back(), burst_p75 = bx.empty() ? 0 : bx[bx.size() * 3 / 4];
  const double locked_median = median(frame);
  MESSAGE("cost: LOCKED median " << locked_median << " us (bare filter " << median(ref) << " us, x" << median(locked_x)
                                 << "); SEARCHING median " << median(search) << " us (x" << median(search_x)
                                 << "); 12-frame burst max " << burst_max << " us (x" << burst_x << ", p75 x" << burst_p75
                                 << " the filter on its frames); design bars 500 / 20 / 6000 us");
#if defined(NDEBUG) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__) && !defined(COOP_SANITIZED)
#if defined(__has_feature)
#if !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer)
#define COOP_ECHO_COST_BARS 1
#endif
#else
#define COOP_ECHO_COST_BARS 1
#endif
#endif
#ifdef COOP_ECHO_COST_BARS
  CHECK(median(locked_x) <= 1.35);
  CHECK(burst_p75 <= 1.38);
  CHECK(median(search_x) <= 0.1);
#endif
}

// Bar 11: the ring between two threads (the tsan lane runs this): what the
// reader gets is what the writer wrote at that count, or a refusal.
TEST_CASE("echo cancel: ring between the mixer's and the capture thread") {
  RefRing ring;
  const std::uint64_t total = 2 * kRate;
  std::atomic_bool done{false};
  std::thread writer([&] {
    std::array<float, kBlock> l{}, r{};
    for (std::uint64_t at = 0; at < total; at += kBlock) {
      for (int i = 0; i < kBlock; ++i) {
        l[static_cast<std::size_t>(i)] = static_cast<float>(at + static_cast<std::uint64_t>(i));
        r[static_cast<std::size_t>(i)] = -static_cast<float>(at + static_cast<std::uint64_t>(i));
      }
      ring.push(l.data(), r.data(), kBlock);
      if (at % 4800 == 0) std::this_thread::yield();
    }
    done.store(true);
  });
  std::uint64_t reads = 0, bad = 0, refused = 0;
  std::array<float, kSamplesPerFrame> l{}, r{};
  while (!done.load() || reads == 0) {
    const std::uint64_t w = ring.written();
    if (w < kSamplesPerFrame) continue;
    const std::uint64_t from = w - kSamplesPerFrame - (reads * 7919) % std::min<std::uint64_t>(w - kSamplesPerFrame + 1, 20000);
    const RefRing::Read got = ring.read(from, kSamplesPerFrame, l.data(), r.data());
    ++reads;
    if (got != RefRing::Read::ok) {
      ++refused;
      continue;
    }
    for (int i = 0; i < kSamplesPerFrame; ++i) {
      const auto v = static_cast<float>(from + static_cast<std::uint64_t>(i));
      if (l[static_cast<std::size_t>(i)] != v || r[static_cast<std::size_t>(i)] != -v) ++bad;
    }
  }
  writer.join();
  CHECK(ring.written() == total);
  CHECK(bad == 0);
  CHECK(reads > refused);
  // Ahead of the writer and long overwritten: refused.
  CHECK(ring.read(total - 10, 20, l.data(), r.data()) == RefRing::Read::ahead);
  RefRing big;
  std::vector<float> zeros(RefRing::kCapacity, 0.0f);
  big.push(zeros.data(), zeros.data(), static_cast<int>(zeros.size()));
  big.push(zeros.data(), zeros.data(), 1000);
  CHECK(big.read(0, 10, l.data(), r.data()) == RefRing::Read::behind);
}

// The reset rules (design 4.4): a restart is a drop with its reason; a close is silent.
TEST_CASE("echo cancel: reset reasons") {
  Feed f = far_feed(10, 101);
  f.echo = echo_of(f, room_at(120));
  make_mic(f, 101);
  Drive d;
  bool restarted = false;
  d.at_block = [&](std::size_t t, EchoCanceller& c) {
    if (!restarted && t >= S(8) && c.state() == EchoCanceller::State::locked) {
      c.reset(EchoBreak::mic_restart);
      restarted = true;
    }
  };
  const Result r = run(f, d);
  REQUIRE(restarted);
  REQUIRE(r.probe.drops >= 1);
  CHECK(r.drops.front().second == EchoBreak::mic_restart);
  EchoCanceller c;
  c.reset(EchoBreak::none);
  CHECK(c.probe().drops == 0);
  CHECK(std::string(coop::voice::EchoBreakName(EchoBreak::no_gain)) == "no gain");
}

