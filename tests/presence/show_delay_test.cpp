// The delay another player is drawn with follows its samples' ages
// (coop/presence/show_delay.hpp, player report #37).

#include <doctest/doctest.h>

#include <cstdint>
#include <algorithm>
#include <random>
#include <string>
#include <vector>

#include "coop/presence/presence.hpp"
#include "coop/presence/show_delay.hpp"

namespace {

using coop::presence::ShowDelay;
namespace proto = coop::protocol;

constexpr std::uint64_t kFloor = 100'000;
constexpr std::uint64_t kStart = 10'000'000;

// 20 samples a second for `seconds`, each `age_us` (+ 0 to `jitter_us`) old
// when it comes; step() every 16 ms. Returns the last delay; `backwards` is
// set when the shown time (now - delay) ever went back.
std::uint64_t feed(ShowDelay& d, std::uint64_t& now, double seconds, std::uint64_t age_us,
                   std::uint64_t jitter_us, bool* backwards = nullptr, std::uint32_t seed = 1,
                   std::uint64_t floor_us = kFloor) {
  std::mt19937 rng(seed);
  std::uniform_int_distribution<std::uint64_t> jitter(0, jitter_us);
  const std::uint64_t end = now + static_cast<std::uint64_t>(seconds * 1e6);
  std::uint64_t next_sample = now;
  std::uint64_t last_shown = 0;
  std::uint64_t delay = 0;
  for (; now < end; now += 16'000) {
    while (next_sample <= now) {
      const std::uint64_t age = age_us + jitter(rng);
      d.seen(now - age, now);
      next_sample += 50'000;
    }
    delay = d.step(now, floor_us);
    const std::uint64_t shown = now - delay;
    if (backwards != nullptr && shown < last_shown) *backwards = true;
    last_shown = shown;
  }
  return delay;
}

}  // namespace

TEST_CASE("show delay: a LAN keeps the old 100 ms") {
  ShowDelay d;
  std::uint64_t now = kStart;
  CHECK(d.step(now, kFloor) == kFloor);
  CHECK(feed(d, now, 5.0, 5'000, 10'000) == kFloor);
}

// interactions-smooth P6: with the 60 ms floor a LAN is drawn at its aim (age + the 60 ms margin), 25-40 ms sooner
// than on the old 100 ms floor, never back in time; over the internet nothing changes; the setting parses safely.
TEST_CASE("show delay: the 60 ms floor shows a LAN sooner, the internet as before") {
  using coop::presence::floor_from_ms;
  using coop::presence::kLanFloorUs;
  {
    ShowDelay d;
    std::uint64_t now = kStart;
    bool backwards = false;
    const std::uint64_t lan = feed(d, now, 5.0, 5'000, 10'000, &backwards, 1, kLanFloorUs);
    CHECK_FALSE(backwards);
    CHECK(lan >= kLanFloorUs);
    CHECK(lan <= 78'000);           // 90th percentile age (<= 15 ms) + 60 ms
    CHECK(kFloor - lan >= 22'000);  // 25-40 ms sooner than the old floor
  }
  {
    ShowDelay old, now_floor;
    std::uint64_t a = kStart, b = kStart;
    CHECK(feed(old, a, 5.0, 150'000, 20'000) == feed(now_floor, b, 5.0, 150'000, 20'000, nullptr, 1, kLanFloorUs));
  }
  CHECK(floor_from_ms(nullptr) == kLanFloorUs);
  CHECK(floor_from_ms("") == kLanFloorUs);
  CHECK(floor_from_ms("100") == coop::presence::kOldFloorUs);
  CHECK(floor_from_ms("45") == 45'000);
  CHECK(floor_from_ms("10") == kLanFloorUs);    // under 30 ms: the default
  CHECK(floor_from_ms("9000") == kLanFloorUs);  // over 600 ms
  CHECK(floor_from_ms("1e2") == kLanFloorUs);
  CHECK(floor_from_ms("99999999999999999999") == kLanFloorUs);
}

TEST_CASE("show delay: 250 ms old samples are drawn behind their age plus a send interval") {
  ShowDelay d;
  std::uint64_t now = kStart;
  bool backwards = false;
  const std::uint64_t delay = feed(d, now, 5.0, 200'000, 80'000, &backwards);
  // The 90th percentile age is about 272 ms; plus the 60 ms margin.
  CHECK(delay >= 300'000);
  CHECK(delay <= 350'000);
  CHECK_FALSE(backwards);
}

TEST_CASE("show delay: it grows at half speed and shrinks slowly, never past its aim, and never goes back") {
  ShowDelay d;
  std::uint64_t now = kStart;
  bool backwards = false;
  feed(d, now, 0.5, 300'000, 0, &backwards);  // the aim jumps to 360 ms at the 8th sample (0.35 s)
  const std::uint64_t early = d.current_us();
  CHECK(early > kFloor);
  CHECK(early < 360'000);  // still on its way
  CHECK(feed(d, now, 2.0, 300'000, 0, &backwards) == 360'000);
  // The line gets better: down by at most 5 % of the time passed.
  const std::uint64_t before = d.current_us();
  feed(d, now, 2.0, 20'000, 0, &backwards);  // the old ages leave the window after ~1.5 s
  CHECK(d.current_us() >= before - 101'000);
  CHECK(d.current_us() < before);
  CHECK(feed(d, now, 10.0, 20'000, 0, &backwards) == kFloor);
  CHECK_FALSE(backwards);
}

TEST_CASE("show delay: a stalled sample does not raise it past kMaxUs, and times of 0 are left out") {
  ShowDelay d;
  std::uint64_t now = kStart;
  for (int i = 0; i < 40; ++i) d.seen(now - 5'000'000, now);
  CHECK(d.target(kFloor) == ShowDelay::kMaxUs);
  ShowDelay e;
  for (int i = 0; i < 40; ++i) e.seen(0, now);
  CHECK(e.target(kFloor) == kFloor);
}

TEST_CASE("show delay: Presence draws each player with its own delay") {
  coop::presence::Presence p;
  proto::Welcome w;
  w.player_number = 1;
  p.on_welcome(w);
  proto::PlayerJoined far_join;
  far_join.player_number = 2;
  far_join.nickname = "Zelda";
  REQUIRE(p.on_joined(far_join));
  proto::PlayerJoined near_join;
  near_join.player_number = 3;
  near_join.nickname = "Saria";
  REQUIRE(p.on_joined(near_join));

  std::uint64_t now = kStart;
  std::uint32_t seq = 0;
  for (int i = 0; i < 100; ++i, now += 50'000) {
    for (std::uint8_t n : {std::uint8_t{2}, std::uint8_t{3}}) {
      proto::PlayerSample s;
      s.player_number = n;
      const std::uint64_t age = n == 2 ? 250'000 : 10'000;
      s.time = {now - age, ++seq};
      s.position = proto::Vec3{static_cast<float>(i), 0.0f, 0.0f};
      p.on_sample(s);
      p.seen(n, s.time.server_time_us, now);
    }
    p.shown(2, now);
    p.shown(3, now);
  }
  CHECK(p.show_delay_us(2) == 310'000);
  CHECK(p.show_delay_us(3) == kFloor);
  CHECK(p.show_delay_us(9) == kFloor);  // not in the session
  // Player 2 is drawn between two samples now, not held past the newest.
  const auto pose = p.shown(2, now);
  REQUIRE(pose);
  CHECK(pose->how == coop::presence::How::interpolated);
  CHECK(pose->at_us == now - 310'000);
}

// fix-players-choppy-0144: a replay of the owner's 5-player play (2026-12-14): the net lines' "late" per player
// (P1 p50 109 / p90 262 ms, P3 165 / 341, P5 247 / 383: a sample's age plus the time since it came) as a one-way age
// of base + uniform jitter; place samples every frame (30 a second), Link's pose at the 4-watcher floor (15 a
// second) or, past near_distance, every 3rd of those. Each 16 ms frame the delay steps and the limbs are drawn at
// now - delay: held (and jumped at the next pose) when that is past the newest pose come. Before: the delay from the
// samples alone; after: seen_pose too.
namespace {

struct Replay {
  double held = 0.0;  // the frames whose shown time was past the newest pose come
  double jumps_per_s = 0.0;  // held -> moving again
  std::uint64_t delay_us = 0;
};

Replay replay(bool poses_seen, std::uint64_t base_us, std::uint64_t jitter_us, std::uint64_t pose_every_us,
              std::uint32_t seed) {
  ShowDelay d;
  std::mt19937 rng(seed);
  std::uniform_int_distribution<std::uint64_t> jitter(0, jitter_us);
  struct Msg {
    std::uint64_t made, at;
    bool pose;
  };
  std::vector<Msg> msgs;
  const std::uint64_t start = kStart, end = kStart + 30'000'000;
  for (std::uint64_t t = start; t < end; t += 33'333) msgs.push_back({t, t + base_us + jitter(rng), false});
  for (std::uint64_t t = start; t < end; t += pose_every_us) msgs.push_back({t, t + base_us + jitter(rng), true});
  std::sort(msgs.begin(), msgs.end(), [](const Msg& a, const Msg& b) { return a.at < b.at; });
  std::size_t next = 0;
  std::uint64_t newest_pose = 0;
  int frames = 0, held = 0, jumps = 0;
  bool was_held = false;
  for (std::uint64_t now = start; now < end; now += 16'000) {
    for (; next < msgs.size() && msgs[next].at <= now; ++next) {
      const Msg& m = msgs[next];
      if (m.pose) {
        newest_pose = (std::max)(newest_pose, m.made);
        if (poses_seen) d.seen_pose(m.made, now, pose_every_us);
      } else {
        d.seen(m.made, now);
      }
    }
    const std::uint64_t delay = d.step(now, coop::presence::kLanFloorUs);
    if (now < start + 5'000'000) continue;  // settled
    ++frames;
    const bool h = newest_pose == 0 || now - delay > newest_pose;
    held += h ? 1 : 0;
    if (was_held && !h) ++jumps;
    was_held = h;
  }
  return {static_cast<double>(held) / frames, jumps / 25.0, d.current_us()};
}

}  // namespace

TEST_CASE("show delay: the 5-player replay draws the limbs between two poses (fix-players-choppy-0144)") {
  struct Case {
    const char* who;
    std::uint64_t base_us, jitter_us, pose_every_us;
  };
  const Case cases[] = {
      {"P1 (late p50 109 ms)", 60'000, 120'000, 66'000},
      {"P3 (late p50 165 ms)", 110'000, 140'000, 66'000},
      {"P5 (late p50 247 ms)", 190'000, 110'000, 66'000},
      {"P3, far (every 3rd pose)", 110'000, 140'000, 198'000},
  };
  std::uint32_t seed = 7;
  for (const Case& c : cases) {
    const Replay before = replay(false, c.base_us, c.jitter_us, c.pose_every_us, seed);
    const Replay after = replay(true, c.base_us, c.jitter_us, c.pose_every_us, seed);
    ++seed;
    MESSAGE(std::string(c.who) << ": limbs held " << before.held * 100 << "% of frames, " << before.jumps_per_s
                  << " jumps/s, delay " << before.delay_us / 1000 << " ms -> held " << after.held * 100 << "%, "
                  << after.jumps_per_s << " jumps/s, delay " << after.delay_us / 1000 << " ms");
    // Near (15 a second) the samples' aim already covered the poses (before: under 1 % held); far (every 3rd
    // pose, 5 a second) it did not (before: ~40 % held, ~5 jumps/s). After: none held in either.
    CHECK(after.held <= before.held);
    CHECK(after.held < 0.01);
    if (c.pose_every_us > 100'000) {
      CHECK(before.held > 0.20);
      CHECK(after.jumps_per_s < before.jumps_per_s / 10);
    }
    CHECK(after.delay_us <= ShowDelay::kMaxUs);
  }
}

TEST_CASE("show delay: poses only raise the aim while they come, by their age and their bones' resend gap") {
  ShowDelay d;
  std::uint64_t now = kStart;
  // Samples 100 ms old: the aim is 160 ms.
  for (int i = 0; i < 32; ++i, now += 33'000) d.seen(now - 100'000, now);
  CHECK(d.target(kFloor) == 160'000);
  // Poses 100 ms old every 66 ms: 100 + 66 + 20 = 186 ms.
  for (int i = 0; i < 32; ++i, now += 66'000) {
    d.seen_pose(now - 100'000, now, 66'000);
    d.seen_pose(now - 100'000, now, 0);  // a pose with no bone sent before: no gap
  }
  CHECK(d.target(kFloor) == 186'000);
  // A pause longer than kMaxPoseGapUs is not the stream's rate.
  d.seen_pose(now + 2'000'000 - 100'000, now + 2'000'000, 2'000'000);
  CHECK(d.target(kFloor) == 186'000);
  // No pose for kPoseStaleUs: the samples' aim alone again.
  now += 2'000'000 + ShowDelay::kPoseStaleUs + 1;
  for (int i = 0; i < 32; ++i, now += 33'000) d.seen(now - 100'000, now);
  CHECK(d.target(kFloor) == 160'000);
  // Times of 0 are left out.
  ShowDelay e;
  for (int i = 0; i < 40; ++i) e.seen_pose(0, now, 66'000);
  CHECK(e.target(kFloor) == kFloor);
}

// fix-players-choppy-0144: Presence measures a pose's gap as the longest time since one of its bones was last sent:
// a bone in every 3rd pose (15 a second) is a 198 ms gap, so the delay covers it; a bone in every pose, 66 ms.
TEST_CASE("show delay: Presence takes the gap of the bone the budget sends least often") {
  auto delay_with = [](int every) {
    coop::presence::Presence p;
    proto::Welcome w;
    w.player_number = 1;
    p.on_welcome(w);
    proto::PlayerJoined join;
    join.player_number = 2;
    join.nickname = "Zelda";
    REQUIRE(p.on_joined(join));
    std::uint64_t now = kStart;
    proto::PlayerSample s;
    s.player_number = 2;
    s.position = proto::Vec3{0, 0, 0};
    for (int k = 0; k < 60; ++k, now += 66'000) {
      s.time = {now - 100'000, static_cast<std::uint32_t>(k + 1)};
      p.on_sample(s);
      p.seen(2, now - 100'000, now);
      proto::PlayerPose pose;
      pose.player_number = 2;
      pose.time = {now - 100'000, static_cast<std::uint32_t>(k + 1)};
      pose.skeleton = 7;
      // A rotation that swings 0.28 rad between one send and the next (packed: w left out, x 0 or 0.14).
      const auto bone = [](std::uint16_t n, bool out) {
        proto::PoseBone b;
        b.bone = n;
        b.rotation = (3u << 30) | ((out ? 611u : 511u) << 20) | (511u << 10) | 511u;
        return b;
      };
      pose.bones.push_back(bone(1, k % 2 == 0));
      if (k % every == 0) pose.bones.push_back(bone(2, k / every % 2 == 0));
      p.seen_pose(2, pose, now);
      p.shown(2, now);
    }
    return p.show_delay_us(2);
  };
  const std::uint64_t each = delay_with(1);
  const std::uint64_t third = delay_with(3);
  MESSAGE("bone in every pose: delay " << each / 1000 << " ms; in every 3rd: " << third / 1000 << " ms");
  CHECK(each == 100'000 + 66'000 + ShowDelay::kPoseMarginUs);
  CHECK(third == 100'000 + 198'000 + ShowDelay::kPoseMarginUs);
}
