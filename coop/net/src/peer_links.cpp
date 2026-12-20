// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop/net/peer_links.hpp"

#include <algorithm>
#include <string>
#include <utility>

#include "coop/protocol/codec.hpp"

namespace coop::net {

namespace proto = coop::protocol;

namespace {
// Newer than `last`, by sender sequence (wraps at 2^32).
bool newer(std::uint32_t seq, const std::optional<std::uint32_t>& last) {
  return !last || static_cast<std::int32_t>(seq - *last) > 0;
}

bool carried(const proto::Message& m) {
  return std::holds_alternative<proto::PlayerSample>(m) || std::holds_alternative<proto::PlayerPose>(m) ||
         std::holds_alternative<proto::NaviSample>(m);
}
}  // namespace

PeerLinks::PeerLinks(PeerLinksConfig config) : config_(std::move(config)) {}

PeerLinks::~PeerLinks() = default;

void PeerLinks::say(const std::string& line) const {
  if (config_.log) config_.log(line);
}

void PeerLinks::frame(LinkFrame kind, std::uint16_t link, std::span<const std::uint8_t> rest) {
  if (!config_.to_helper) return;
  // Made at its final size: gcc 15 gives a false -Wfree-nonheap-object for reserve + push_back here.
  std::vector<std::uint8_t> out(3 + rest.size());
  out[0] = static_cast<std::uint8_t>(kind);
  out[1] = static_cast<std::uint8_t>(link & 0xff);
  out[2] = static_cast<std::uint8_t>(link >> 8);
  std::copy(rest.begin(), rest.end(), out.begin() + 3);
  config_.to_helper(out);
}

void PeerLinks::link_says(std::uint8_t other, const Link& l, bool up, bool worse) {
  if (!config_.to_server) return;
  proto::PeerLink m{other, l.number, up};
  m.poses_by_server = pose_step_ >= 2;
  m.worse = worse;
  config_.to_server(m);
}

std::optional<double> PeerLinks::late_us(const proto::Message& m) const {
  const auto* s = std::get_if<proto::PlayerSample>(&m);
  if (s == nullptr || !config_.server_now_us) return std::nullopt;
  const std::uint64_t now = config_.server_now_us();
  if (now == 0 || s->time.server_time_us == 0) return std::nullopt;
  return static_cast<double>(now) - static_cast<double>(s->time.server_time_us);
}

namespace {
void smooth(std::optional<double>& into, double v) { into = into ? *into + (v - *into) / 8.0 : v; }
}  // namespace

bool PeerLinks::up(std::uint8_t other) const {
  const auto it = links_.find(other);
  return it != links_.end() && it->second.up;
}

void PeerLinks::offer(const proto::PeerOffer& offer, std::uint8_t own_number) {
  if (own_number == 0 || offer.other == own_number || offer.link == 0 || offer.member == 0) return;
  if (links_.count(offer.other) != 0) close(offer.other, "a new offer");
  Link l;
  l.number = offer.link;
  l.member = offer.member;
  l.cipher = std::make_unique<proto::TrafficCipher>(proto::derive_peer_keys(offer.pair_key, own_number < offer.other));
  l.near_distance = offer.near_distance;
  l.far_pose_every = offer.far_pose_every == 0 ? 1 : offer.far_pose_every;
  std::array<std::uint8_t, 8> member{};
  for (std::size_t i = 0; i < member.size(); ++i) member[i] = static_cast<std::uint8_t>(offer.member >> (8 * i));
  frame(LinkFrame::open, offer.link, member);
  links_.emplace(offer.other, std::move(l));
  say("coop: net: Steam link with P" + std::to_string(offer.other) + " offered");
}

void PeerLinks::close(std::uint8_t other, const char* why) {
  const auto it = links_.find(other);
  if (it == links_.end()) return;
  frame(LinkFrame::close, it->second.number, {});
  if (why != nullptr) say("coop: net: Steam link with P" + std::to_string(other) + " closed (" + why + ")");
  links_.erase(it);
  if (links_.empty()) {   // (a new place, new links: the pose upload is judged again from the start)
    pose_step_ = 0;
    pose_window_us_ = 0;
    pose_bytes_ = 0;
  }
}

void PeerLinks::end(const proto::PeerEnd& end) {
  const auto it = links_.find(end.other);
  if (it == links_.end() || it->second.number != end.link) return;
  close(end.other, "the server ended it");
}

void PeerLinks::clear() {
  while (!links_.empty()) close(links_.begin()->first, "the server link dropped");
  own_position_.reset();
}

void PeerLinks::send(const proto::Message& message) {
  if (links_.empty() || !carried(message)) return;
  const bool pose = std::holds_alternative<proto::PlayerPose>(message);
  if (const auto* s = std::get_if<proto::PlayerSample>(&message); s != nullptr && s->position) {
    own_position_ = s->position;
  }
  std::vector<std::uint8_t> plain;
  if (proto::encode(message, plain) != proto::Error::none) return;
  for (auto& [other, l] : links_) {
    if (pose) {
      bool near = true;
      if (own_position_ && l.position) {
        const auto& a = *own_position_;
        const auto& b = *l.position;
        const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
        near = dx * dx + dy * dy + dz * dz <= l.near_distance * l.near_distance;
      }
      if (pose_step_ >= 2) continue;   // (over the cap: poses by the server)
      if (pose_step_ == 1) near = false;   // (over the cap: every link as far)
      const bool take = near || l.far_pose_every <= 1 || l.pose_count % l.far_pose_every == 0;
      ++l.pose_count;
      if (!take) continue;
    }
    const auto sealed = l.cipher->seal(proto::kChannelPlayerSamples, plain);
    if (!sealed) continue;
    frame(LinkFrame::data, l.number, *sealed);
    if (pose) pose_bytes_ += 3 + sealed->size();
  }
}

void PeerLinks::heard(const proto::Message& message) {
  if (!std::holds_alternative<proto::PlayerSample>(message)) return;
  const auto from = proto::sender_of(message);
  if (!from) return;
  const auto it = links_.find(*from);
  if (it == links_.end()) return;
  if (const auto late = late_us(message)) smooth(it->second.server_late_us, *late);
}

std::optional<proto::Message> PeerLinks::receive(std::span<const std::uint8_t> bytes, std::uint64_t now_us) {
  if (bytes.size() < 3 || bytes[0] != static_cast<std::uint8_t>(LinkFrame::data)) return std::nullopt;
  const std::uint16_t number = static_cast<std::uint16_t>(bytes[1] | (bytes[2] << 8));
  auto it = links_.begin();
  while (it != links_.end() && it->second.number != number) ++it;
  if (it == links_.end()) return std::nullopt;
  Link& l = it->second;
  std::vector<std::uint8_t> plain;
  if (l.cipher->open(proto::kChannelPlayerSamples, bytes.subspan(3), plain) != proto::OpenError::none) {
    return std::nullopt;
  }
  proto::Message m;
  if (proto::decode(plain, m) != proto::Error::none || !carried(m)) return std::nullopt;
  // The sender's own player field is never trusted: the link says who it is (as the server's set_sender).
  if (!proto::set_sender(m, it->first)) return std::nullopt;
  if (const auto* s = std::get_if<proto::PlayerSample>(&m); s != nullptr && s->position) l.position = s->position;
  if (const auto late = late_us(m)) smooth(l.link_late_us, *late);
  l.last_us = now_us;
  if (!l.up && ++l.received >= config_.up_after) {
    l.up = true;
    link_says(it->first, l, true);
    say("coop: net: Steam link with P" + std::to_string(it->first) + " up");
  }
  return m;
}

void PeerLinks::tick(std::uint64_t now_us) {
  std::vector<std::uint8_t> worse;
  for (auto& [other, l] : links_) {
    // Later than the server path (both smoothed): for worse_for_us, put down (one line, both latenesses).
    if (l.link_late_us && l.server_late_us && *l.link_late_us > *l.server_late_us) {
      if (l.worse_since_us == 0) l.worse_since_us = now_us == 0 ? 1 : now_us;
      if (now_us >= l.worse_since_us + config_.worse_for_us) {
        worse.push_back(other);
        continue;
      }
    } else {
      l.worse_since_us = 0;
    }
    if (!l.up || now_us < l.last_us + config_.silent_us) continue;
    l.up = false;
    l.received = 0;
    link_says(other, l, false);
    say("coop: net: Steam link with P" + std::to_string(other) + " down (quiet 1 s): through the server again");
  }
  for (const std::uint8_t other : worse) {
    const Link& l = links_.at(other);
    const auto ms = [](double us) { return std::to_string(static_cast<long long>(us / 1000.0)); };
    say("coop: net: Steam link with P" + std::to_string(other) + " put down: later than the server path for " +
        std::to_string(config_.worse_for_us / 1'000'000) + " s (link " + ms(*l.link_late_us) + " ms, server " +
        ms(*l.server_late_us) + " ms): through the server again");
    link_says(other, l, false, true);
    close(other, nullptr);
  }
  // Pose upload share: one window a second while links are open.
  if (config_.pose_cap_bytes_per_second == 0 || pose_step_ >= 2) return;
  if (links_.size() < 2) {
    // One link carries each pose at most once: one more pose stream, which is the cap itself, so a lone near link
    // (two Steam guests side by side) is never cut to far poses by its own seal and frame bytes.
    pose_window_us_ = 0;
    pose_bytes_ = 0;
    return;
  }
  if (pose_window_us_ == 0) {
    pose_window_us_ = now_us == 0 ? 1 : now_us;
    pose_bytes_ = 0;
    return;
  }
  if (now_us < pose_window_us_ + 1'000'000) return;
  const std::uint64_t per_second = pose_bytes_ * 1'000'000 / (now_us - pose_window_us_);
  pose_window_us_ = now_us;
  pose_bytes_ = 0;
  if (per_second <= config_.pose_cap_bytes_per_second) return;
  ++pose_step_;
  const std::string head = "coop: net: Steam links pose upload " + std::to_string(per_second / 1000) +
                           " KB/s over the " + std::to_string(config_.pose_cap_bytes_per_second / 1000) +
                           " KB/s cap: ";
  if (pose_step_ == 1) {
    say(head + "every link gets far poses only");
    return;
  }
  say(head + "poses go through the server again");
  for (const auto& [other, l] : links_) {
    if (l.up) link_says(other, l, true);   // (the server relays this game's poses to the linked ones again)
  }
}

bool PeerLinks::fresh(const proto::Message& message) {
  const auto from = proto::sender_of(message);
  if (!from) return true;
  const auto it = links_.find(*from);
  if (it == links_.end()) return true;
  Link& l = it->second;
  if (const auto* s = std::get_if<proto::PlayerSample>(&message)) {
    if (!newer(s->time.sequence, l.sample_seq)) return false;
    l.sample_seq = s->time.sequence;
  } else if (const auto* p = std::get_if<proto::PlayerPose>(&message)) {
    if (!newer(p->time.sequence, l.pose_seq)) return false;
    l.pose_seq = p->time.sequence;
  }
  return true;
}

}  // namespace coop::net
