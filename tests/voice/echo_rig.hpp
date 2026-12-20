// SPDX-License-Identifier: GPL-3.0-or-later
//
// The echo rig (design-voice-echo-cancel-0143, phase 0): a far voice played
// through a real Engine (receive -> render), a "room" that carries the
// rendered sound from the speakers back into the microphone, and the same
// Engine's capture fed in game-frame bursts. Everything is generated from a
// seed: no recorded speech, nothing written to disk.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "coop/voice/engine.hpp"

namespace echo_rig {

using coop::voice::kSamplesPerFrame;

inline constexpr int kRate = 48000;
inline constexpr int kBlock = 240;  // the mixer's 5 ms

struct Rng {
  std::uint64_t state;
  explicit Rng(std::uint64_t seed) : state(seed * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull) {}
  std::uint64_t next() {  // splitmix64
    std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  double uniform() { return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0); }  // [0, 1)
  double gauss() {
    const double u1 = std::max(uniform(), 1e-12);
    const double u2 = uniform();
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * u2);
  }
};

inline double db_to_lin(double db) { return std::pow(10.0, db / 20.0); }

inline double rms(const std::vector<float>& x, std::size_t from, std::size_t to) {
  double sum = 0;
  for (std::size_t i = from; i < to; ++i) sum += static_cast<double>(x[i]) * x[i];
  return to > from ? std::sqrt(sum / static_cast<double>(to - from)) : 0.0;
}

// Where a talker speaks: phrases of talk_s seconds with pause_s between,
// the first starting at start_s. Frame-aligned (20 ms).
struct Talk {
  double start_s = 0.5;
  double talk_s = 1.6;
  double pause_s = 0.8;
  bool talking(std::size_t frame) const {
    const double t = static_cast<double>(frame) * kSamplesPerFrame / kRate - start_s;
    if (t < 0) return false;
    return std::fmod(t, talk_s + pause_s) < talk_s;
  }
};

// Speech-like sound, full scale 1.0: noise shaped by a 300 to 3400 Hz band,
// in syllables of 3 to 6 Hz (raised-cosine bursts of random strength) while
// `talk` says so, silence between. Scaled so its RMS over the talking frames
// is rms_dbfs.
inline std::vector<float> speech(std::uint64_t seed, std::size_t samples, double rms_dbfs, const Talk& talk = {}) {
  Rng rng(seed);
  std::vector<float> out(samples, 0.0f);
  const double dt = 1.0 / kRate;
  const double hp_rc = 1.0 / (6.283185307179586 * 300.0), hp_a = hp_rc / (hp_rc + dt);
  const double lp_rc = 1.0 / (6.283185307179586 * 3400.0), lp_a = dt / (lp_rc + dt);
  double hp_y = 0, hp_x = 0, lp1 = 0, lp2 = 0;
  std::size_t syl_at = 0, syl_len = 0;
  double syl_amp = 0;
  for (std::size_t i = 0; i < samples; ++i) {
    const double x = rng.gauss();
    hp_y = hp_a * (hp_y + x - hp_x);
    hp_x = x;
    lp1 += lp_a * (hp_y - lp1);
    lp2 += lp_a * (lp1 - lp2);
    if (i >= syl_at + syl_len) {
      syl_at = i;
      syl_len = static_cast<std::size_t>(kRate / (3.0 + 3.0 * rng.uniform()));
      syl_amp = 0.4 + 0.6 * rng.uniform();
    }
    const double ph = static_cast<double>(i - syl_at) / static_cast<double>(syl_len);
    const double env = syl_amp * std::pow(std::sin(3.141592653589793 * ph), 2.0);
    if (talk.talking(i / kSamplesPerFrame)) out[i] = static_cast<float>(lp2 * env);
  }
  double sum = 0;
  std::size_t n = 0;
  for (std::size_t i = 0; i < samples; ++i) {
    if (!talk.talking(i / kSamplesPerFrame)) continue;
    sum += static_cast<double>(out[i]) * out[i];
    ++n;
  }
  const double level = n > 0 ? std::sqrt(sum / static_cast<double>(n)) : 0.0;
  if (level > 0) {
    const double g = db_to_lin(rms_dbfs) / level;
    for (auto& v : out) v = static_cast<float>(v * g);
  }
  return out;
}

// The way from our speakers to our microphone.
struct Room {
  double delay_ms = 120;     // speakers -> microphone, the device queues included
  double echo_dbfs = -35;    // the echo's RMS at the microphone while the far voice plays
  double ir_ms = 60;         // the reflections' spread after the direct sound
  double decay_ms = 20;      // their decay (1/e)
  int taps = 48;             // reflections per channel
  double drift_ppm = 0;      // the microphone's clock against the speakers'
  bool soft_clip = false;    // tiny speakers: tanh at full scale
  std::uint64_t seed = 7;
};

// The echo at the microphone (full scale 1.0) from the two speaker channels.
// `talking` marks the samples whose level defines echo_dbfs (the far voice
// played): the echo is scaled so its RMS over them, after the delay, is
// echo_dbfs.
inline std::vector<float> room_echo(const Room& room, const std::vector<float>& left, const std::vector<float>& right,
                                    const std::vector<bool>& talking) {
  const std::size_t n = left.size();
  Rng rng(room.seed);
  struct Tap {
    std::size_t lag;
    float gain;
  };
  std::array<std::vector<Tap>, 2> ir;
  const auto delay = static_cast<std::size_t>(room.delay_ms * kRate / 1000.0);
  for (int c = 0; c < 2; ++c) {
    ir[static_cast<std::size_t>(c)].push_back({delay, 1.0f});
    for (int k = 0; k < room.taps; ++k) {
      const double at_ms = 1.0 + rng.uniform() * room.ir_ms;
      const double g = std::exp(-at_ms / room.decay_ms) * (rng.uniform() < 0.5 ? -0.6 : 0.6) * (0.3 + 0.7 * rng.uniform());
      ir[static_cast<std::size_t>(c)].push_back({delay + static_cast<std::size_t>(at_ms * kRate / 1000.0), static_cast<float>(g)});
    }
  }
  std::vector<float> e(n, 0.0f);
  for (int c = 0; c < 2; ++c) {
    const std::vector<float>& x = c == 0 ? left : right;
    for (const Tap& t : ir[static_cast<std::size_t>(c)]) {
      for (std::size_t i = t.lag; i < n; ++i) e[i] += t.gain * x[i - t.lag];
    }
  }
  if (room.drift_ppm != 0) {  // the microphone samples at (1 + ppm) of the speakers' rate
    std::vector<float> d(n, 0.0f);
    const double step = 1.0 + room.drift_ppm * 1e-6;
    for (std::size_t i = 0; i < n; ++i) {
      const double at = static_cast<double>(i) * step;
      const auto k = static_cast<std::size_t>(at);
      if (k + 1 >= n) break;
      const double f = at - static_cast<double>(k);
      d[i] = static_cast<float>(e[k] * (1.0 - f) + e[k + 1] * f);
    }
    e.swap(d);
  }
  double sum = 0;
  std::size_t m = 0;
  for (std::size_t i = delay; i < n; ++i) {
    if (!talking[i - delay]) continue;
    sum += static_cast<double>(e[i]) * e[i];
    ++m;
  }
  const double level = m > 0 ? std::sqrt(sum / static_cast<double>(m)) : 0.0;
  const double g = level > 0 ? db_to_lin(room.echo_dbfs) / level : 0.0;
  for (auto& v : e) {
    v = static_cast<float>(v * g);
    if (room.soft_clip) v = std::tanh(v);
  }
  return e;
}

inline std::int16_t to_pcm(float v) {
  const float s = std::round(std::clamp(v, -1.0f, 1.0f) * 32767.0f);
  return static_cast<std::int16_t>(s);
}

// A pass-through codec: the encoder keeps every frame it is asked to send
// (the "sent PCM") and puts the frame's number in the packet; the decoder
// plays the far voice's frame of that number.
struct Shared {
  std::vector<std::int16_t> far;   // the far voice's PCM, the frames the network brings
  std::vector<std::int16_t> sent;  // our encoder's frames, in order
};

struct PassEncoder : coop::voice::Encoder {
  Shared* shared;
  explicit PassEncoder(Shared* s) : shared(s) {}
  std::size_t encode(std::span<const std::int16_t> pcm, std::span<std::uint8_t> out) override {
    if (pcm.size() != static_cast<std::size_t>(kSamplesPerFrame) || out.size() < 2) return 0;
    shared->sent.insert(shared->sent.end(), pcm.begin(), pcm.end());
    out[0] = 1;
    out[1] = 0;
    return 2;
  }
};

struct PassDecoder : coop::voice::Decoder {
  Shared* shared;
  explicit PassDecoder(Shared* s) : shared(s) {}
  bool decode(std::span<const std::uint8_t> packet, bool, std::span<std::int16_t> pcm) override {
    std::fill(pcm.begin(), pcm.end(), std::int16_t{0});
    if (packet.size() != 2) return true;  // concealment: silence
    const std::size_t frame = static_cast<std::size_t>(packet[0] | (packet[1] << 8));
    const std::size_t at = frame * kSamplesPerFrame;
    if (at + kSamplesPerFrame <= shared->far.size()) std::copy_n(shared->far.begin() + static_cast<std::ptrdiff_t>(at), kSamplesPerFrame, pcm.begin());
    return true;
  }
};

struct Case {
  Room room;
  bool echo = true;            // false: a silent echo path (headphones)
  double far_dbfs = -20;       // the far voice as it arrives
  Talk far_talk{};
  double near_dbfs = -200;     // our own voice at the microphone (-200: none)
  Talk near_talk{3.0, 1.2, 2.4};
  double noise_dbfs = -70;     // the room's noise at the microphone
  double seconds = 12;
  int burst_samples = 800;     // our microphone handed over once a game frame (60 fps)
  coop::voice::Mode mode = coop::voice::Mode::open_mic;
  std::uint64_t seed = 1;
  bool echo_cancel = false;    // phase 1's canceller (false: today's gate alone, the baseline)
  bool key_held = false;       // push to talk's key, held all run
  double stats_from_s = 0;     // Run::stats_from: the counts at this time (pass 2)
};

struct Run {
  coop::voice::Engine::Stats stats;
  coop::voice::Engine::Stats stats_from;  // at Case::stats_from_s
  std::vector<std::int16_t> mic;   // what the microphone gave (echo + near + noise)
  std::vector<std::int16_t> sent;  // what our encoder sent
  std::vector<float> left, right;  // what the engine rendered (the voices into the game's mix)
};

namespace detail {

inline coop::protocol::VoiceFrame far_frame(std::uint16_t sequence, std::size_t frame, bool end) {
  coop::protocol::VoiceFrame v;
  v.player_number = 2;
  v.sequence = sequence;
  if (end) {
    v.flags = coop::protocol::voice::end;
  } else {
    v.opus = {static_cast<std::uint8_t>(frame & 0xff), static_cast<std::uint8_t>((frame >> 8) & 0xff)};
  }
  return v;
}

inline coop::voice::CodecFactory codecs(Shared* shared) {
  coop::voice::CodecFactory f;
  f.encoder = [shared] { return std::make_unique<PassEncoder>(shared); };
  f.decoder = [shared] { return std::make_unique<PassDecoder>(shared); };
  return f;
}

// One run of the clock: the far voice's frames arrive as they are made,
// render every 5 ms, and (when mic is given) our microphone handed to
// capture every burst. Returns the rendered channels.
inline void drive(coop::voice::Engine& e, const Case& c, std::size_t samples, const std::vector<std::int16_t>* mic,
                  std::vector<float>& left, std::vector<float>& right, coop::voice::Engine::Stats* from = nullptr) {
  const auto from_at = static_cast<std::size_t>(c.stats_from_s * kRate);
  left.assign(samples, 0.0f);
  right.assign(samples, 0.0f);
  e.set_listener(coop::voice::Listener{});
  e.set_speaker(2, coop::voice::Vec3{1, 0, -2});
  std::vector<coop::protocol::VoiceFrame> out;
  std::size_t next_frame = 0;  // the far voice's next frame to arrive
  std::uint16_t sequence = 0;
  bool was_talking = false;
  std::size_t captured = 0, next_burst = static_cast<std::size_t>(c.burst_samples);
  std::array<float, kBlock> l{}, r{};
  for (std::size_t t = 0; t + kBlock <= samples; t += kBlock) {
    const std::uint64_t now_us = t * 1000 / 48;
    // Frames arrive once whole (20 ms after they start).
    while ((next_frame + 1) * kSamplesPerFrame <= t) {
      const bool talking = c.far_talk.talking(next_frame);
      if (talking) {
        e.receive(far_frame(sequence++, next_frame, false), now_us);
      } else if (was_talking) {
        e.receive(far_frame(sequence++, 0, true), now_us);
      }
      was_talking = talking;
      ++next_frame;
    }
    l.fill(0.0f);
    r.fill(0.0f);
    float* ptr[2] = {l.data(), r.data()};
    e.render(ptr, 2, kBlock, now_us);
    std::copy(l.begin(), l.end(), left.begin() + static_cast<std::ptrdiff_t>(t));
    std::copy(r.begin(), r.end(), right.begin() + static_cast<std::ptrdiff_t>(t));
    if (mic != nullptr && t + kBlock >= next_burst) {
      const std::size_t upto = std::min(t + kBlock, mic->size());
      if (from != nullptr && captured <= from_at && from_at < upto) *from = e.stats();
      e.capture(std::span<const std::int16_t>(mic->data() + captured, upto - captured), c.key_held, out);
      captured = upto;
      next_burst += static_cast<std::size_t>(c.burst_samples);
    }
  }
}

}  // namespace detail

inline Run run(const Case& c) {
  const auto samples = static_cast<std::size_t>(c.seconds * kRate) / kSamplesPerFrame * kSamplesPerFrame;
  Shared shared;
  const std::vector<float> far = speech(c.seed * 3 + 1, samples, c.far_dbfs, c.far_talk);
  shared.far.resize(samples);
  for (std::size_t i = 0; i < samples; ++i) shared.far[i] = to_pcm(far[i]);
  coop::voice::Settings s;
  s.gate.mode = c.mode;
  s.echo_cancel = c.echo_cancel;
  Run run;
  // Pass 1: what our speakers play (render does not depend on capture).
  {
    coop::voice::Engine e(detail::codecs(&shared), s);
    detail::drive(e, c, samples, nullptr, run.left, run.right);
  }
  std::vector<bool> played(samples, false);
  for (std::size_t i = 0; i < samples; ++i) played[i] = run.left[i] != 0.0f || run.right[i] != 0.0f;
  std::vector<float> mic(samples, 0.0f);
  if (c.echo) mic = room_echo(c.room, run.left, run.right, played);
  if (c.near_dbfs > -150) {
    const std::vector<float> near = speech(c.seed * 3 + 2, samples, c.near_dbfs, c.near_talk);
    for (std::size_t i = 0; i < samples; ++i) mic[i] += near[i];
  }
  Rng noise(c.seed * 3 + 3);
  const double nl = db_to_lin(c.noise_dbfs);
  for (auto& v : mic) v += static_cast<float>(noise.gauss() * nl);
  run.mic.resize(samples);
  for (std::size_t i = 0; i < samples; ++i) run.mic[i] = to_pcm(mic[i]);
  // Pass 2: the same play, with the microphone captured as the game does.
  coop::voice::Engine e(detail::codecs(&shared), s);
  std::vector<float> l2, r2;
  detail::drive(e, c, samples, &run.mic, l2, r2, &run.stats_from);
  run.stats = e.stats();
  run.sent = std::move(shared.sent);
  return run;
}

}  // namespace echo_rig
