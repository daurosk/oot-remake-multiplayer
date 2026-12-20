// SPDX-License-Identifier: GPL-3.0-or-later
// Steam guest links on the game's side (coop/net/peer_links.hpp; design-steam-relay-0144 phase 5): frames to the
// guest helper, the pair-key seal, up after 8, down after 1 s, the player number from the link, doubles, tiers.
#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "coop/net/peer_links.hpp"
#include "coop/protocol/codec.hpp"

using namespace coop::net;
using namespace coop::protocol;

namespace {
using Frame = std::vector<std::uint8_t>;

struct Side {
  std::vector<Frame> frames;
  std::vector<PeerLink> told;
  std::vector<std::string> logs;
  std::uint64_t server_now = 0;   // the server clock (0: unknown, no lateness check)
  PeerLinks links;
  explicit Side(std::uint32_t pose_cap = 160'000)
      : links([this, pose_cap] {
          PeerLinksConfig c;
          c.to_helper = [this](std::span<const std::uint8_t> f) { frames.emplace_back(f.begin(), f.end()); };
          c.to_server = [this](const PeerLink& l) { told.push_back(l); };
          c.log = [this](const std::string& s) { logs.push_back(s); };
          c.server_now_us = [this] { return server_now; };
          c.pose_cap_bytes_per_second = pose_cap;
          return c;
        }()) {}
  bool logged(const std::string& part) const {
    return std::any_of(logs.begin(), logs.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
  }
  std::vector<Frame> take(std::uint8_t kind) {
    std::vector<Frame> out, rest;
    for (Frame& f : frames) (f[0] == kind ? out : rest).push_back(std::move(f));
    frames = std::move(rest);
    return out;
  }
};

PeerOffer offer_of(std::uint8_t other, std::uint64_t member, std::uint8_t key_byte = 7) {
  PeerOffer o;
  o.other = other;
  o.link = 9;
  o.member = member;
  o.pair_key.fill(key_byte);
  o.near_distance = 100.0f;
  o.far_pose_every = 3;
  return o;
}

PlayerSample sample(std::uint32_t seq, Vec3 at = {0, 0, 0}) {
  PlayerSample s;
  s.time = {1, seq};
  s.position = at;
  return s;
}
}  // namespace

TEST_CASE("peer links: an offer opens a link to the offered member, and streams cross it sealed") {
  Side a, b;   // players 2 and 3
  a.links.offer(offer_of(3, 0xB0B), 2);
  b.links.offer(offer_of(2, 0xA11), 3);
  const auto open = a.take(static_cast<std::uint8_t>(LinkFrame::open));
  REQUIRE(open.size() == 1);
  CHECK(open[0] == Frame{1, 9, 0, 0x0B, 0x0B, 0, 0, 0, 0, 0, 0});
  b.take(static_cast<std::uint8_t>(LinkFrame::open));

  a.links.send(Message{sample(1)});
  auto data = a.take(static_cast<std::uint8_t>(LinkFrame::data));
  REQUIRE(data.size() == 1);
  // Sealed: the plain message is not in the frame.
  Frame plain;
  REQUIRE(encode(Message{sample(1)}, plain) == Error::none);
  CHECK(std::search(data[0].begin(), data[0].end(), plain.begin(), plain.end()) == data[0].end());
  const auto got = b.links.receive(data[0], 1000);
  REQUIRE(got);
  REQUIRE(std::holds_alternative<PlayerSample>(*got));
  CHECK(std::get<PlayerSample>(*got).player_number == 2);   // from the link, not the message

  // Other types never cross; a wrong key or link number opens nothing.
  Side c;
  c.links.offer(offer_of(2, 0xA11, /*key*/ 8), 3);
  a.links.send(Message{sample(2)});
  data = a.take(static_cast<std::uint8_t>(LinkFrame::data));
  REQUIRE(data.size() == 1);
  CHECK_FALSE(c.links.receive(data[0], 1000));
  Frame other_link = data[0];
  other_link[1] = 8;
  CHECK_FALSE(b.links.receive(other_link, 1000));
  Chat chat;
  chat.text = "hi";
  a.links.send(Message{chat});
  CHECK(a.frames.empty());
}

TEST_CASE("peer links: up after 8 streams, down after a quiet second, the sender's own player field is overwritten") {
  Side a, b;
  a.links.offer(offer_of(3, 0xB0B), 2);
  b.links.offer(offer_of(2, 0xA11), 3);
  a.frames.clear();
  for (std::uint32_t i = 1; i <= 8; ++i) {
    PlayerSample s = sample(i);
    s.player_number = i == 1 ? 4 : 0;   // a lie about who it is: the link says 2
    a.links.send(Message{s});
    for (const Frame& f : a.take(static_cast<std::uint8_t>(LinkFrame::data))) {
      const auto m = b.links.receive(f, 1000 * i);
      REQUIRE(m);
      CHECK(std::get<PlayerSample>(*m).player_number == 2);
    }
    CHECK(b.told.size() == (i < 8 ? 0u : 1u));
  }
  REQUIRE(b.told.size() == 1);
  CHECK(b.told[0] == PeerLink{2, 9, true});
  CHECK(b.links.up(2));
  b.links.tick(8000 + 999'000);
  CHECK(b.told.size() == 1);
  b.links.tick(8000 + 1'000'000);
  REQUIRE(b.told.size() == 2);
  CHECK(b.told[1] == PeerLink{2, 9, false});
  CHECK_FALSE(b.links.up(2));
  bool said_up = false;
  for (const std::string& l : b.logs) said_up = said_up || l == "coop: net: Steam link with P2 up";
  CHECK(said_up);
}

TEST_CASE("peer links: doubles by either path are dropped by sequence, ends and drops close links") {
  Side b;
  b.links.offer(offer_of(2, 0xA11), 3);
  PlayerSample s = sample(5);
  s.player_number = 2;
  CHECK(b.links.fresh(Message{s}));
  CHECK_FALSE(b.links.fresh(Message{s}));   // the same one by the other path
  s.time.sequence = 4;
  CHECK_FALSE(b.links.fresh(Message{s}));   // older
  s.time.sequence = 6;
  CHECK(b.links.fresh(Message{s}));
  s.player_number = 4;   // a player with no link: never judged
  CHECK(b.links.fresh(Message{s}));
  CHECK(b.links.fresh(Message{s}));

  b.frames.clear();
  b.links.end(PeerEnd{2, 8});   // another link's number: nothing
  CHECK(b.frames.empty());
  b.links.end(PeerEnd{2, 9});
  REQUIRE(b.frames.size() == 1);
  CHECK(b.frames[0] == Frame{3, 9, 0});
  CHECK(b.links.empty());
  b.links.offer(offer_of(2, 0xA11), 3);
  b.frames.clear();
  b.links.clear();
  CHECK(b.frames.size() == 1);
  CHECK(b.links.empty());
  // No offer while not joined, or for ourselves.
  b.links.offer(offer_of(2, 0xA11), 0);
  b.links.offer(offer_of(3, 0xA11), 3);
  CHECK(b.links.empty());
}

TEST_CASE("peer links: poses go every one while near, every far_pose_every-th while far") {
  Side a, b;
  a.links.offer(offer_of(3, 0xB0B), 2);
  b.links.offer(offer_of(2, 0xA11), 3);
  // B says where it is, over the link.
  b.links.send(Message{sample(1, {1000.0f, 0, 0})});
  for (const Frame& f : b.take(static_cast<std::uint8_t>(LinkFrame::data))) REQUIRE(a.links.receive(f, 1000));
  a.links.send(Message{sample(1, {0, 0, 0})});   // far: 1000 > 100
  a.frames.clear();
  PlayerPose pose;
  pose.skeleton = 7;
  PoseBone bone;
  bone.bone = 3;
  bone.rotation = std::uint32_t{0xDFF7FDFFu};
  pose.bones.push_back(bone);
  for (int i = 0; i < 9; ++i) a.links.send(Message{pose});
  CHECK(a.take(static_cast<std::uint8_t>(LinkFrame::data)).size() == 3);
  a.links.send(Message{sample(2, {990.0f, 0, 0})});   // near now
  a.frames.clear();
  for (int i = 0; i < 9; ++i) a.links.send(Message{pose});
  CHECK(a.take(static_cast<std::uint8_t>(LinkFrame::data)).size() == 9);
}

namespace {
PlayerPose a_pose() {
  PlayerPose pose;
  pose.skeleton = 7;
  PoseBone bone;
  bone.bone = 3;
  bone.rotation = std::uint32_t{0xDFF7FDFFu};
  pose.bones.push_back(bone);
  return pose;
}

// One step of A's samples, stamped at t (server clock): B hears it by the server at t + by_server and by the link at
// t + by_link (us), and judges at the later one.
void both_paths(Side& a, Side& b, std::uint32_t seq, std::uint64_t t, std::uint64_t by_server, std::uint64_t by_link) {
  PlayerSample s = sample(seq);
  s.time.server_time_us = t;
  s.player_number = 2;
  b.server_now = t + by_server;
  b.links.heard(Message{s});
  a.links.send(Message{s});
  b.server_now = t + by_link;
  for (const Frame& f : a.take(static_cast<std::uint8_t>(LinkFrame::data))) REQUIRE(b.links.receive(f, b.server_now));
  b.links.tick(std::max(t + by_server, t + by_link));
}
}  // namespace

TEST_CASE("peer links: a link later than the server path for 5 s is put down, one line with both latenesses") {
  Side a, b;
  a.links.offer(offer_of(3, 0xB0B), 2);
  b.links.offer(offer_of(2, 0xA11), 3);
  a.frames.clear();
  b.frames.clear();
  std::uint64_t t = 10'000'000;
  std::uint32_t seq = 1;
  // Better by the link for 6 s: kept.
  for (int i = 0; i < 120; ++i, t += 50'000) both_paths(a, b, seq++, t, 60'000, 20'000);
  CHECK_FALSE(b.links.empty());
  CHECK(std::none_of(b.told.begin(), b.told.end(), [](const PeerLink& l) { return l.worse; }));
  // Later by the link for 4.5 s, then better again: the 5 s start over.
  for (int i = 0; i < 90; ++i, t += 50'000) both_paths(a, b, seq++, t, 30'000, 90'000);
  for (int i = 0; i < 40; ++i, t += 50'000) both_paths(a, b, seq++, t, 30'000, 5'000);
  CHECK_FALSE(b.links.empty());
  // Later by the link for 5 s: put down, PEER_LINK worse, CLOSE to the helper, one line.
  for (int i = 0; i < 110 && !b.links.empty(); ++i, t += 50'000) both_paths(a, b, seq++, t, 30'000, 90'000);
  CHECK(b.links.empty());
  REQUIRE_FALSE(b.told.empty());
  CHECK(b.told.back().worse);
  CHECK_FALSE(b.told.back().up);
  CHECK(b.told.back().link == 9);
  CHECK(b.take(static_cast<std::uint8_t>(LinkFrame::close)).size() == 1);
  const auto put = std::count_if(b.logs.begin(), b.logs.end(),
                                 [](const std::string& l) { return l.find("put down") != std::string::npos; });
  CHECK(put == 1);
  CHECK(b.logged("Steam link with P2 put down: later than the server path for 5 s (link "));
  CHECK(b.logged(" ms, server "));
  CHECK_FALSE(b.logged("closed ("));   // (the put-down line is the only one)
  // The server's PEER_END that follows changes nothing.
  b.links.end(PeerEnd{2, 9});
  CHECK(b.frames.empty());
}

TEST_CASE("peer links: no lateness check without the server clock or samples by both paths") {
  Side a, b;
  a.links.offer(offer_of(3, 0xB0B), 2);
  b.links.offer(offer_of(2, 0xA11), 3);
  a.frames.clear();
  std::uint64_t t = 10'000'000;
  // Link samples only (the server stopped relaying before any came by it): nothing to compare.
  for (std::uint32_t i = 1; i <= 200; ++i, t += 50'000) {
    PlayerSample s = sample(i);
    s.time.server_time_us = t;
    a.links.send(Message{s});
    b.server_now = t + 200'000;
    for (const Frame& f : a.take(static_cast<std::uint8_t>(LinkFrame::data))) REQUIRE(b.links.receive(f, t));
    b.links.tick(t);
  }
  CHECK_FALSE(b.links.empty());
}

TEST_CASE("peer links: pose upload over the cap -> far poses on every link, then poses by the server, once each") {
  Side a(/*pose_cap*/ 300), b, c;   // A (2) linked to B (3) and C (4)
  a.links.offer(offer_of(3, 0xB0B), 2);
  b.links.offer(offer_of(2, 0xA11), 3);
  PeerOffer ac = offer_of(4, 0xC0C, 8), ca = offer_of(2, 0xA11, 8);
  ac.link = ca.link = 10;
  a.links.offer(ac, 2);
  c.links.offer(ca, 4);
  // Both of A's links are up (8 of B's and of C's samples came over them).
  for (std::uint32_t i = 1; i <= 8; ++i) {
    for (Side* s : {&b, &c}) {
      s->links.send(Message{sample(i)});
      for (const Frame& f : s->take(static_cast<std::uint8_t>(LinkFrame::data))) REQUIRE(a.links.receive(f, 1000));
    }
  }
  REQUIRE(a.links.up(3));
  REQUIRE(a.links.up(4));
  a.frames.clear();
  a.told.clear();
  const PlayerPose pose = a_pose();
  std::uint64_t now = 1'000;
  std::uint32_t seq = 9;
  const auto second = [&](int poses) {   // 50 poses in one second; B's and C's samples keep A's links up
    std::size_t sent = 0;
    for (int i = 0; i < poses; ++i) {
      a.links.send(Message{pose});
      sent += a.take(static_cast<std::uint8_t>(LinkFrame::data)).size();
      now += 1'000'000 / static_cast<std::uint64_t>(poses);
      for (Side* s : {&b, &c}) {
        s->links.send(Message{sample(seq)});
        for (const Frame& f : s->take(static_cast<std::uint8_t>(LinkFrame::data))) REQUIRE(a.links.receive(f, now));
      }
      ++seq;
      a.links.tick(now);
    }
    return sent;
  };
  a.links.tick(now);   // (the window opens)
  CHECK(second(50) == 100);   // near (no position known): every one, on both links
  CHECK(a.links.pose_step() == 1);
  CHECK(a.logged("Steam links pose upload "));
  CHECK(a.logged("KB/s cap: every link gets far poses only"));
  CHECK(a.told.empty());
  CHECK(second(50) == 34);   // every 3rd (pose counts 50-99) on each link, still over the cap
  CHECK(a.links.pose_step() == 2);
  CHECK(a.logged("poses go through the server again"));
  REQUIRE(a.told.size() == 2);
  CHECK(a.told[0].up);
  CHECK(a.told[0].poses_by_server);
  CHECK(a.told[1].poses_by_server);
  CHECK(second(50) == 0);
  // Samples and Navi stay on the link.
  a.links.send(Message{sample(1)});
  a.links.send(Message{NaviSample{}});
  CHECK(a.take(static_cast<std::uint8_t>(LinkFrame::data)).size() == 4);   // (on both links)
  const auto lines = std::count_if(a.logs.begin(), a.logs.end(),
                                   [](const std::string& l) { return l.find("pose upload") != std::string::npos; });
  CHECK(lines == 2);
  // A quiet second says down with poses still by the server; every link closed: judged afresh.
  a.links.tick(now + 2'000'000);
  REQUIRE(a.told.size() == 4);
  CHECK_FALSE(a.told[2].up);
  CHECK(a.told[2].poses_by_server);
  a.links.clear();
  CHECK(a.links.pose_step() == 0);
}

TEST_CASE("peer links: one link is never cut by the pose cap (it is one more pose stream at most)") {
  Side a(/*pose_cap*/ 300), b;
  a.links.offer(offer_of(3, 0xB0B), 2);
  b.links.offer(offer_of(2, 0xA11), 3);
  for (std::uint32_t i = 1; i <= 8; ++i) {
    b.links.send(Message{sample(i)});
    for (const Frame& f : b.take(static_cast<std::uint8_t>(LinkFrame::data))) REQUIRE(a.links.receive(f, 1000));
  }
  REQUIRE(a.links.up(3));
  a.frames.clear();
  const PlayerPose pose = a_pose();
  std::uint64_t now = 1'000;
  std::size_t sent = 0;
  for (int i = 0; i < 150; ++i) {   // 3 s of 50 poses a second, far over a 300 B/s cap
    a.links.send(Message{pose});
    sent += a.take(static_cast<std::uint8_t>(LinkFrame::data)).size();
    now += 20'000;
    b.links.send(Message{sample(9 + static_cast<std::uint32_t>(i))});
    for (const Frame& f : b.take(static_cast<std::uint8_t>(LinkFrame::data))) REQUIRE(a.links.receive(f, now));
    a.links.tick(now);
  }
  CHECK(sent == 150);
  CHECK(a.links.pose_step() == 0);
  CHECK_FALSE(a.logged("pose upload"));
}

TEST_CASE("peer links: PEER_LINK flags byte round-trips, the 4-byte form reads as no flags") {
  for (const PeerLink& l : {PeerLink{3, 9, true, true, false}, PeerLink{3, 9, false, false, true},
                            PeerLink{3, 9, false, true, true}, PeerLink{3, 9, true}}) {
    Frame bytes;
    REQUIRE(encode(Message{l}, bytes) == Error::none);
    Message back;
    REQUIRE(decode(bytes, back) == Error::none);
    CHECK(std::get<PeerLink>(back) == l);
  }
  Frame plain, flagged;
  REQUIRE(encode(Message{PeerLink{3, 9, true}}, plain) == Error::none);
  REQUIRE(encode(Message{PeerLink{3, 9, true, true}}, flagged) == Error::none);
  CHECK(flagged.size() == plain.size() + 1);
  // up with worse is no word a game says; unknown flag bits are refused.
  Frame bad = flagged;
  bad.back() = 2;
  Message out;
  CHECK(decode(bad, out) != Error::none);
  bad.back() = 4;
  CHECK(decode(bad, out) != Error::none);
}

TEST_CASE("peer links: PEER_OFFER, PEER_LINK and PEER_END round-trip, by their senders and channel only") {
  PeerOffer o = offer_of(3, 0x0110000100000B0Bull);
  for (const Message& m : {Message{o}, Message{PeerLink{3, 9, true}}, Message{PeerLink{3, 9, false}},
                           Message{PeerEnd{3, 9}}}) {
    Frame bytes;
    REQUIRE(encode(m, bytes) == Error::none);
    Message back;
    REQUIRE(decode(bytes, back) == Error::none);
    CHECK(back == m);
    CHECK(channel_of(type_of(m)) == kChannelSession);
  }
  CHECK(static_cast<int>(MessageType::peer_offer) == 665);
  CHECK(static_cast<int>(MessageType::peer_link) == 666);
  CHECK(static_cast<int>(MessageType::peer_end) == 667);
  CHECK(may_send(Sender::server, MessageType::peer_offer));
  CHECK_FALSE(may_send(Sender::client, MessageType::peer_offer));
  CHECK_FALSE(may_send(Sender::client, MessageType::peer_end));
  CHECK(may_send(Sender::client, MessageType::peer_link));
  CHECK_FALSE(may_send(Sender::server, MessageType::peer_link));
  CHECK_FALSE(allowed_on_channel(MessageType::peer_offer, kChannelPlayerSamples));
  // Refused: no member, no link, no player, a bad tier.
  Frame bytes;
  PeerOffer bad = o;
  bad.member = 0;
  CHECK(encode(Message{bad}, bytes) != Error::none);
  bad = o;
  bad.link = 0;
  CHECK(encode(Message{bad}, bytes) != Error::none);
  bad = o;
  bad.other = 0;
  CHECK(encode(Message{bad}, bytes) != Error::none);
  bad = o;
  bad.far_pose_every = 0;
  CHECK(encode(Message{bad}, bytes) != Error::none);
  CHECK(encode(Message{PeerLink{0, 9, true}}, bytes) != Error::none);
  CHECK(encode(Message{PeerEnd{3, 0}}, bytes) != Error::none);
}
