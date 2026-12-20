// SPDX-License-Identifier: GPL-3.0-or-later
//
// Today's open mic on speakers, measured (design-voice-echo-cancel-0143,
// phase 0): how much of the others' speech the gate sends back, by echo
// level and delay. The numbers are pinned so the canceller (phase 1) is
// measured against them on the same rig.
#include <doctest/doctest.h>

#include <cstdio>

#include "echo_rig.hpp"

using namespace coop::voice;

namespace {

double fraction(const echo_rig::Run& r) {
  return r.stats.echo_frames > 0 ? static_cast<double>(r.stats.echo_sent) / static_cast<double>(r.stats.echo_frames) : 0.0;
}

}  // namespace

TEST_CASE("echo baseline: the gate's echo guard by echo level and delay") {
  struct Row {
    double echo_dbfs;
    double delay_ms;
    double low, high;  // the pinned fraction echo_sent / echo_frames
  };
  // Pinned from the measured numbers (MESSAGE below, MSVC 12-13: -45 dBFS
  // 0.233 / 0.188 / 0.205, -35 dBFS 0.943 / 0.894 / 0.799, -25 dBFS 0.962 /
  // 0.911 / 0.816), +-0.06 for float differences between compilers. Even
  // -45 dBFS leaks about a fifth: the syllables' peaks pass the raised gate.
  // The fraction falls with the delay only because the guard's window starts
  // when the voice plays, before its echo comes back.
  const Row rows[] = {
      {-45, 30, 0.17, 0.29},  {-45, 120, 0.13, 0.25},  {-45, 300, 0.14, 0.27},
      {-35, 30, 0.88, 1.00},  {-35, 120, 0.83, 0.95},  {-35, 300, 0.74, 0.86},
      {-25, 30, 0.90, 1.00},  {-25, 120, 0.85, 0.97},  {-25, 300, 0.76, 0.88},
  };
  for (const Row& row : rows) {
    echo_rig::Case c;
    c.room.echo_dbfs = row.echo_dbfs;
    c.room.delay_ms = row.delay_ms;
    const echo_rig::Run r = echo_rig::run(c);
    const double f = fraction(r);
    char line[160];
    std::snprintf(line, sizeof line, "echo %.0f dBFS, delay %.0f ms: heard %llu, sent %llu (%llu opens), fraction %.3f, all sent %llu",
                  row.echo_dbfs, row.delay_ms, static_cast<unsigned long long>(r.stats.echo_frames),
                  static_cast<unsigned long long>(r.stats.echo_sent), static_cast<unsigned long long>(r.stats.echo_opens), f,
                  static_cast<unsigned long long>(r.sent.size() / kSamplesPerFrame));
    MESSAGE(line);
    CHECK(r.stats.echo_frames > 300);  // ~5 phrases of 1.6 s heard
    CHECK(f >= row.low);
    CHECK(f <= row.high);
  }
}

TEST_CASE("echo baseline: push to talk never counts, whatever the speakers play") {
  echo_rig::Case c;
  c.room.echo_dbfs = -25;
  c.mode = Mode::push_to_talk;
  const echo_rig::Run r = echo_rig::run(c);
  CHECK(r.stats.echo_frames == 0);
  CHECK(r.stats.echo_sent == 0);
  CHECK(r.sent.empty());  // the key is never held
}

TEST_CASE("echo baseline: headphones (a silent echo path) send nothing back, our own words over theirs count") {
  echo_rig::Case quiet;
  quiet.echo = false;
  const echo_rig::Run q = echo_rig::run(quiet);
  CHECK(q.stats.echo_frames > 300);
  CHECK(q.stats.echo_sent == 0);
  CHECK(q.sent.empty());

  echo_rig::Case talk = quiet;
  talk.near_dbfs = -25;  // we talk at times while they do
  const echo_rig::Run t = echo_rig::run(talk);
  CHECK(t.stats.echo_frames == q.stats.echo_frames);  // the window is the far voice's, not ours
  CHECK(t.stats.echo_sent > 0);
  CHECK(t.stats.echo_opens > 0);
  CHECK(t.stats.echo_opens <= t.stats.echo_sent);
}
