// SPDX-License-Identifier: GPL-3.0-or-later
// build-sync-net-lanes-0144 P1: lanes, the send cap, the ring check and the lane lines (coop/net/lanes.hpp).
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "coop/net/lanes.hpp"

using namespace coop::net;
namespace proto = coop::protocol;
using proto::MessageType;

TEST_CASE("lanes: each kind of traffic in its lane, and what may be skipped over the cap") {
  CHECK(lane_of(MessageType::player_pose) == Lane::pose);
  CHECK(lane_of(MessageType::player_sample) == Lane::player);
  CHECK(lane_of(MessageType::navi_sample) == Lane::navi);
  CHECK(lane_of(MessageType::navi_state) == Lane::navi);
  CHECK(lane_of(MessageType::object_sample) == Lane::objects);
  CHECK(lane_of(MessageType::link_sound) == Lane::sounds);
  CHECK(lane_of(MessageType::damage) == Lane::hits);
  CHECK(lane_of(MessageType::door_play) == Lane::world);
  CHECK(lane_of(MessageType::flag_set) == Lane::flags);
  CHECK(lane_of(MessageType::object_owner) == Lane::owners);
  CHECK(lane_of(MessageType::chat) == Lane::session);
  CHECK(lane_of(MessageType::event_ring) == Lane::session);
  CHECK(lane_of_type(9999) == Lane::session);
  // Never skipped: what would leave the games apart.
  for (const Lane l : {Lane::session, Lane::flags, Lane::owners, Lane::hits, Lane::world}) CHECK(shed_tier(l) == 0);
  // The least needed first.
  CHECK(shed_tier(Lane::navi) > shed_tier(Lane::pose));
  CHECK(shed_tier(Lane::sounds) > shed_tier(Lane::objects));
  CHECK(shed_tier(Lane::pose) > shed_tier(Lane::player));
  CHECK(sheddable(proto::Message{proto::LinkSound{0, "Foo"}}));
  CHECK(sheddable(proto::Message{proto::NaviSample{}}));
  CHECK_FALSE(sheddable(proto::Message{proto::Chat{0, "hi"}}));
  // A held effect's end always goes, or the copy would play the loop for good.
  proto::LinkEffect end;
  end.flags = proto::kLinkEffectEnd;
  end.name = "Charge";
  CHECK_FALSE(sheddable(proto::Message{end}));
  end.flags = 0;
  CHECK(sheddable(proto::Message{end}));
}

TEST_CASE("send cap: the least needed lane is skipped first, every lane again once the budget refills") {
  SendBudget b(1000);  // 1000 bytes a second
  std::uint64_t t = 1'000'000;
  CHECK(b.allow(3, t));
  b.charge(600, t);  // 400 left: under tier 3's floor (500), over tier 2's (250)
  CHECK_FALSE(b.allow(3, t));
  CHECK(b.allow(2, t));
  CHECK(b.allow(1, t));
  b.charge(300, t);  // 100 left
  CHECK_FALSE(b.allow(2, t));
  CHECK(b.allow(1, t));
  b.charge(500, t);  // -400: only tier 0 goes
  CHECK_FALSE(b.allow(1, t));
  CHECK(b.allow(0, t));
  t += 1'000'000;  // a second later: full again (never above a second's worth)
  CHECK(b.allow(3, t));
  t += 5'000'000;
  b.charge(600, t);
  CHECK_FALSE(b.allow(3, t));
  // No cap: everything goes.
  SendBudget none(0);
  none.charge(1'000'000, t);
  CHECK(none.allow(3, t));
}

TEST_CASE("send cap from the kit's switch: KB/s, 0 none, a bad value the default") {
  CHECK(send_cap_from_kbs(nullptr) == kDefaultSendKbs * 1000);
  CHECK(send_cap_from_kbs("") == kDefaultSendKbs * 1000);
  CHECK(send_cap_from_kbs("abc") == kDefaultSendKbs * 1000);
  CHECK(send_cap_from_kbs("-5") == kDefaultSendKbs * 1000);
  CHECK(send_cap_from_kbs("0") == 0);
  CHECK(send_cap_from_kbs("64") == 64'000);
  CHECK(send_cap_from_kbs("99999999999") == kMaxSendKbs * 1000);
}

TEST_CASE("lane lines: one per lane with traffic, lost only for a ring lane") {
  LaneTable t;
  t.sent(Lane::pose, 45'000 * 30);
  t.received(Lane::pose, 60'100 * 30);
  t.skipped(Lane::navi);
  t.skipped(Lane::navi);
  t.received(Lane::sounds, 3000);
  t.lost(Lane::sounds, 4);
  const auto lanes = t.take();
  CHECK(lane_lines(lanes, 30'000) == std::vector<std::string>{
                                        "pose: out 45.0 KB/s, in 60.1 KB/s, skipped 0, lost -",
                                        "sounds: out 0.0 KB/s, in 0.1 KB/s, skipped 0, lost 4",
                                        "navi: out 0.0 KB/s, in 0.0 KB/s, skipped 2, lost -"});
  CHECK(t.take().empty());  // taken
}

namespace {
proto::EventRing ring_of_player(std::uint8_t p, std::uint32_t sounds, std::uint32_t world) {
  return proto::EventRing{p, {{0, sounds}, {1, world}}};
}
void came(RingCheck& r, std::uint8_t p, proto::RingLane lane, int n) {
  for (int i = 0; i < n; ++i) r.received(p, lane);
}
}  // namespace

TEST_CASE("ring check: what a player sent and never came, while both were in one scene") {
  RingCheck r;
  r.scene(0, "KokiriForest");
  r.scene(2, "KokiriForest");
  // The first ring after a scene change and the one after it count nothing (the server's scene moves apart a little).
  CHECK(r.ring(ring_of_player(2, 0, 0)) == std::array<std::uint64_t, 2>{0, 0});
  came(r, 2, proto::RingLane::sounds, 3);
  CHECK(r.ring(ring_of_player(2, 3, 0)) == std::array<std::uint64_t, 2>{0, 0});
  // Now it counts: 5 sounds and 2 world events sent, 3 and 2 came.
  came(r, 2, proto::RingLane::sounds, 3);
  came(r, 2, proto::RingLane::world, 2);
  CHECK(r.ring(ring_of_player(2, 8, 2)) == std::array<std::uint64_t, 2>{2, 0});
  // A sound that passed its ring (held in the server's queue): counted in the next ring, no loss either time.
  came(r, 2, proto::RingLane::sounds, 2);
  CHECK(r.ring(ring_of_player(2, 9, 2)) == std::array<std::uint64_t, 2>{0, 0});
  CHECK(r.ring(ring_of_player(2, 10, 2)) == std::array<std::uint64_t, 2>{0, 0});
  // It went to another scene: what it sent there never came here, and that is no loss.
  r.scene(2, "LostWoods");
  CHECK(r.ring(ring_of_player(2, 20, 5)) == std::array<std::uint64_t, 2>{0, 0});
  CHECK(r.ring(ring_of_player(2, 30, 5)) == std::array<std::uint64_t, 2>{0, 0});
  // Back with us: the two rings after count nothing, then they count again.
  r.scene(2, "KokiriForest");
  CHECK(r.ring(ring_of_player(2, 31, 5)) == std::array<std::uint64_t, 2>{0, 0});
  CHECK(r.ring(ring_of_player(2, 32, 5)) == std::array<std::uint64_t, 2>{0, 0});
  came(r, 2, proto::RingLane::world, 1);
  CHECK(r.ring(ring_of_player(2, 32, 7)) == std::array<std::uint64_t, 2>{0, 1});
  // Its game joined again: its count went back, nothing is counted, then from there on as before.
  CHECK(r.ring(ring_of_player(2, 1, 1)) == std::array<std::uint64_t, 2>{0, 0});
  CHECK(r.ring(ring_of_player(2, 4, 1)) == std::array<std::uint64_t, 2>{3, 0});
  // Counts wrap at 2^32.
  RingCheck w;
  w.scene(0, "A");
  w.scene(3, "A");
  w.ring(ring_of_player(3, 0xfffffffeu, 0));
  w.ring(ring_of_player(3, 0xfffffffeu, 0));
  w.ring(ring_of_player(3, 0xfffffffeu, 0));
  came(w, 3, proto::RingLane::sounds, 3);
  CHECK(w.ring(ring_of_player(3, 2, 0)) == std::array<std::uint64_t, 2>{1, 0});
}

TEST_CASE("ring check: a player who left starts again, and our own scene change pauses every count") {
  RingCheck r;
  r.scene(0, "A");
  r.scene(2, "A");
  for (int i = 0; i < 2; ++i) r.ring(ring_of_player(2, 0, 0));
  r.ring(ring_of_player(2, 0, 0));
  r.scene(0, "B");  // we left
  r.scene(0, "A");  // and came back at once
  CHECK(r.ring(ring_of_player(2, 5, 0)) == std::array<std::uint64_t, 2>{0, 0});
  CHECK(r.ring(ring_of_player(2, 6, 0)) == std::array<std::uint64_t, 2>{0, 0});
  CHECK(r.ring(ring_of_player(2, 7, 0)) == std::array<std::uint64_t, 2>{1, 0});
  r.forget(2);
  r.scene(2, "A");
  CHECK(r.ring(ring_of_player(2, 100, 0)) == std::array<std::uint64_t, 2>{0, 0});
  // A ring from a number out of range or a newer build's lane is passed over.
  CHECK(r.ring(proto::EventRing{0, {{0, 5}}}) == std::array<std::uint64_t, 2>{0, 0});
  CHECK(r.ring(proto::EventRing{2, {{5, 5}}}) == std::array<std::uint64_t, 2>{0, 0});
}
