// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Steam guest links (reports/design-steam-relay-0144 phase 5, design-direct-links-0142 r4). Two guests who both
// joined through the Steam link and stand in one place are offered a link by the server (PEER_OFFER: the other's
// Steam member id, a pair key, a link number; never an address). This game's guest helper (squadala-steam-link)
// carries the link over Steam's relays; the game talks to it on 127.0.0.1 with frames (steam_link/README.md,
// "Guest links"): [u8 kind][u16 link, little-endian] then OPEN: u64 member | DATA: the sealed message | CLOSE.
// Only PLAYER_SAMPLE, PLAYER_POSE and NAVI_SAMPLE go on a link, sealed with the pair key (TrafficCipher); the server
// still gets every sample. Pure: no sockets here (Client owns the socket), so tests drive it directly.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "coop/protocol/messages.hpp"
#include "coop/protocol/traffic_crypto.hpp"

namespace coop::net {

enum class LinkFrame : std::uint8_t { open = 1, data = 2, close = 3 };

struct PeerLinksConfig {
  std::function<void(std::span<const std::uint8_t>)> to_helper;   // one frame to the guest helper's link port
  std::function<void(const protocol::PeerLink&)> to_server;       // PEER_LINK, on the session channel
  std::function<void(const std::string&)> log;                    // the game's log ("coop: net: ...")
  std::uint32_t up_after = 8;                // streams received over a link before this side says up
  std::uint64_t silent_us = 1'000'000;       // a link this quiet is down (the server relays again)
  // Link worse than the server path (design-direct-links-0142 4.4 / r4): the server clock now (Client::server_now_us;
  // 0 or unset: no check). A sample's lateness is that minus its stamp; both paths carry the same stamp, so the two
  // latenesses differ by the paths alone, whatever the sender's clock offset. Later by the link for worse_for_us
  // (smoothed, 1/8 a sample): the link is put down (PEER_LINK worse; the server ends it).
  std::function<std::uint64_t()> server_now_us;
  std::uint64_t worse_for_us = 5'000'000;
  // Pose upload over all links (design risk: every linked peer gets this game's poses from its own upload, a pose
  // stream being about 160 KB/s before tiers, docs/protocol.md "Interest"). Over this a second: first every link
  // gets every far_pose_every-th pose, then (still over) poses go by the server again (PEER_LINK poses_by_server).
  // 0: no cap. Default: one whole pose stream, so links never cost more than one more server stream.
  std::uint32_t pose_cap_bytes_per_second = 160'000;
};

class PeerLinks {
 public:
  explicit PeerLinks(PeerLinksConfig config);
  ~PeerLinks();
  PeerLinks(const PeerLinks&) = delete;
  PeerLinks& operator=(const PeerLinks&) = delete;

  // PEER_OFFER from the server: the link opens (OPEN to the helper). A second offer for the same player replaces
  // the first. own_number: this game's player number (0: not joined; ignored).
  void offer(const protocol::PeerOffer& offer, std::uint8_t own_number);
  // PEER_END: that link closes (CLOSE to the helper); unknown links are ignored.
  void end(const protocol::PeerEnd& end);
  // The link to the server dropped: every link closes (no play outside the session).
  void clear();
  // One of our own streams as sent to the server: also to every link, by the server's tiers (PLAYER_SAMPLE and
  // NAVI_SAMPLE always; PLAYER_POSE every one while near, else every far_pose_every-th). Other types: nothing.
  void send(const protocol::Message& message);
  // A frame from the helper: the message inside (its player field is the link's other player, never what it
  // said), or nothing (another kind, an unknown link, a packet that does not open, a type a link never carries).
  std::optional<protocol::Message> receive(std::span<const std::uint8_t> frame, std::uint64_t now_us);
  // A message that came by the server (Client: before the double check): the server path's lateness of a linked
  // player's PLAYER_SAMPLE.
  void heard(const protocol::Message& message);
  // Silence: a link quiet for silent_us says down. A link later than the server path for worse_for_us is put down.
  // The pose upload of the last second against the cap.
  void tick(std::uint64_t now_us);
  // False for a PLAYER_SAMPLE or PLAYER_POSE of a linked player whose sequence came already (by the link or the
  // server, while both carry it); every other message is fresh.
  bool fresh(const protocol::Message& message);

  bool empty() const { return links_.empty(); }
  bool up(std::uint8_t other) const;
  // 0: poses by every link by its tiers; 1: every far_pose_every-th to all; 2: poses by the server.
  int pose_step() const { return pose_step_; }

 private:
  struct Link {
    std::uint16_t number = 0;
    std::uint64_t member = 0;
    std::unique_ptr<protocol::TrafficCipher> cipher;
    float near_distance = 0.0f;
    std::uint8_t far_pose_every = 1;
    std::uint32_t pose_count = 0;
    std::uint32_t received = 0;   // streams over the link since it was last down
    std::uint64_t last_us = 0;
    bool up = false;
    std::optional<protocol::Vec3> position;   // the other's, from its last linked sample
    std::optional<std::uint32_t> sample_seq, pose_seq;   // the other's newest given, by either path
    std::optional<double> link_late_us, server_late_us;    // the other's samples, smoothed, by each path
    std::uint64_t worse_since_us = 0;                       // 0: the link is not later
  };
  void link_says(std::uint8_t other, const Link& l, bool up, bool worse = false);
  std::optional<double> late_us(const protocol::Message& m) const;
  void frame(LinkFrame kind, std::uint16_t link, std::span<const std::uint8_t> rest);
  void close(std::uint8_t other, const char* why);   // why null: no line (the caller wrote one)
  void say(const std::string& line) const;

  PeerLinksConfig config_;
  std::map<std::uint8_t, Link> links_;   // by the other player's number
  std::optional<protocol::Vec3> own_position_;
  int pose_step_ = 0;
  std::uint64_t pose_window_us_ = 0;   // 0: no window open
  std::uint64_t pose_bytes_ = 0;       // sealed pose bytes to the helper in this window
};

}  // namespace coop::net
