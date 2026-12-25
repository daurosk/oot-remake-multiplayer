#pragma once

// Builds the local player's PLAYER_SAMPLE, PLAYER_STATUS and PLAYER_EQUIP
// messages, once per emulated frame, as docs/protocol.md asks: a sample every
// frame the player moves (at most one per min_gap_us) and at least 4 a second
// while still, a status and
// the equipment on every change. It returns encoded messages; the caller
// sends them (coop::net::Client).

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/host/outgoing.hpp"
#include "coop/host/player_reader.hpp"
#include "coop/protocol/messages/player.hpp"

namespace coop::host {

struct SamplerSettings {
  // Longest time between two samples while still. 200 ms keeps above 4 a
  // second even when frames come late.
  std::uint64_t keepalive_us = 200'000;
  // Shortest time between two samples, except for a scene or age change
  // (issue 106): frame() runs once per presented frame, and high refresh
  // (Ctrl+U) presents up to 165 a second. 14 ms lets every frame through at
  // 60 (with jitter) and gives 48-60 a second at 120-165.
  std::uint64_t min_gap_us = 14'000;
  // Smaller changes than this, in game units, are not movement.
  float still_distance = 1.0e-3f;
  // Smaller changes in any quaternion component are not turning.
  float still_rotation = 1.0e-4f;
  // Game units per metre: velocity on the wire is metres a second. 1 until a
  // run measures the game's unit.
  float units_per_metre = 1.0f;
  // Two readings further apart than this give no velocity (a stall or load).
  std::uint64_t max_velocity_gap_us = 250'000;
  // Faster than this, in metres a second, is a warp: no velocity is sent.
  float max_speed = 200.0f;
  // The player's colour, 0xRRGGBB (coop-options.ini `color`), sent in
  // PLAYER_EQUIP with the equipment. Unset: none is sent, and the others use
  // this player's slot colour (protocol::slot_color).
  std::optional<std::uint32_t> color;
};

// jitter-b: the server time of the game frame a reading is from: `server_now_us` less `age_us`
// (how long ago that frame ran; 0 not known). An age past kFrameAgeMaxUs (a pause, a load) is
// not that frame: now.
inline constexpr std::uint64_t kFrameAgeMaxUs = 250'000;  // a 4 fps frame (review-jitter)
// Row 391: a game frame older than this at least (and twice the mean frame time) is a stall.
inline constexpr std::uint64_t kStallMinUs = 50'000;
// puppet-smooth-405-2 (owner rc7 field run: B 'P65 steps ... uneven 0.35 (worst 20.52)', one near-zero drawn step
// next to a normal one about every 5 s while A had ~1 present over 40 ms per 5 s): a still sample (velocity 0) for
// every stall over stall_after_us() (2 frames, ~66 ms) put a stop into a run on the others' screens: presence eased
// the puppet to rest at the stall's time, its Follower rested it, then the next frame's sample rushed it on. The
// others draw kFloorUs (100 ms) late, so a game frame that comes within kStillStallUs is still in time to be
// joined to the one before (no stop, no carrying on past the last sample): only a stall longer than that is a
// standstill worth saying. Below the old 100 ms show delay floor by a 10 ms margin. interactions-smooth P6 put the
// floor at 60 ms (coop/presence kLanFloorUs), but a LAN's delay is its aim (90th percentile age + 60 ms margin, ~65-80
// ms): a 60-90 ms stall is carried on with its velocity (Settings::extrapolate_us) and joined, no stop; kept.
inline constexpr std::uint64_t kStillStallUs = 90'000;
inline std::uint64_t frame_aligned_us(std::uint64_t server_now_us, std::uint64_t age_us) {
  if (age_us == 0 || age_us > kFrameAgeMaxUs || age_us > server_now_us) return server_now_us;
  return server_now_us - age_us;
}

// PLAYER_STATUS's bits for this frame (docs/protocol.md, docs/puppet.md "Away"), from the bits sent last:
// - loading: no Link to read (the game loads a scene or a save, or shows its title), or the title's menu is up;
//   menus count for nothing then, and in_cutscene and dead keep what they were (a load inside an event, a Game Over's
//   reload);
// - in_cutscene: our Link in an event (G1: our_link_in_event); an unknown event state keeps the bit;
// - in_menu: a game menu is in front (PlayerReading::in_menu);
// - paused: a game menu is in front and our Link is in no event: the pause menu or the panel, which stop the game's
//   world (a talk's choices are a menu inside an event: the world runs on);
// - dead: our Link's life at 0 (PlayerReading::dead) or the Game Over screen up (game_over); unknown keeps the bit.
std::uint8_t status_bits(std::uint8_t previous, const std::optional<PlayerReading>& reading, bool title_up);

// pause-run-v2 phase 3 (docs/pause-world.md, reports/design-pause-run-v2.md): which of the PLAYER_STATUS bits in `mask`
// say "that player's world stands still". With the host's "World runs" in force (CoopPauseWorldMode::InForce) an event
// stops only its own cast (phase 1: the game's non-member pause is refused), so in_cutscene means only "shielded" (not
// a target: PvP, lifts, the away rules) and no longer "stopped": nothing is handed over or caught up because of it.
// paused, loading, in_menu and dead keep their meaning. Not in force (solo, co-op idle, option off): `mask` as is.
inline std::uint8_t world_stopped_bits(std::uint8_t mask, bool world_runs_in_force) {
  return world_runs_in_force ? static_cast<std::uint8_t>(mask & ~protocol::status::in_cutscene) : mask;
}

// Our world stands still with no game menu in front (row 164 follow-up): the quick-switch item menu stops the world
// as the pause menu does, but patch 0018's menu state does not name it (it is no screen with a focused button), so a
// player there was "playing" to every away rule: a lift they led held the others, a boss they owned stood still on
// every screen. Read from the game itself: our Link's main animation (its AS slot 0) at a rate other than 0 whose frame
// and place do not move for kStillUs while no event runs. Any change, or an animation at rate 0 (a pose held on
// purpose), is a running world. One per game, fed every reading.
// LICHII_COOP_STILL's value: WorldStill feeds `paused` only when it is "1" (pr-navi-01112: opt-in, off by default;
// a held animation frame is no paused world: aiming, a ledge, a ladder, ice, a Like-Like's hold, a shock).
inline bool world_still_on(const char* value) { return value != nullptr && std::string_view(value) == "1"; }

class WorldStill {
 public:
  static constexpr std::uint64_t kStillUs = 300'000;  // 0.3 s: a held animation frame for that long is no game frame
  static constexpr float kFrameEpsilon = 1e-3f;      // AS frames
  static constexpr float kPlaceEpsilon = 1e-3f;      // metres

  // This reading at `now_us`; true while our world stands still.
  bool step(const PlayerReading& reading, std::uint64_t now_us) {
    return step(reading.animation ? &*reading.animation : nullptr, reading.position,
                reading.event_running.value_or(false), now_us);
  }
  // The same from its parts: `animation` null is not judged (none read, or not the game's own: a carried Link's
  // reading plays the carried pose, CoopLiftPlayerGame::CarriedPose, held at one frame while its carrier stands).
  bool step(const protocol::Animation* animation, const Vec3& position, bool event, std::uint64_t now_us);
  bool still() const { return still_; }

 private:
  bool seen_ = false;
  bool still_ = false;
  std::string name_;
  float frame_ = 0.0f;
  Vec3 place_{};
  std::uint64_t changed_us_ = 0;
};

class Sampler {
 public:
  explicit Sampler(SamplerSettings settings = {}) : settings_(settings) {}

  // One emulated frame. `server_now_us` is coop::net::Client::server_now_us();
  // call only once the client is welcomed (it has a clock offset). The
  // status, if any, comes first in the result. No reading (no Link) sends no
  // sample, only the status `loading`; so does the title stay (issue #341):
  // from the frame `title_up` comes until a reading of a live Link
  // (PlayerReading::link_actor) with the title's menu down. The game's
  // GameUI copy of Link's pose stays readable after Link is destroyed, so a
  // reading alone does not end it: the others would keep a frozen Link where
  // this player quit, kept alive by every keep-alive, or see it pop back at
  // the old spot while the save loads.
  // Row 391: `present_us` is the present's own server time (0: not known), when
  // `server_now_us` is the stamp of the game frame it reads (frame_aligned_us).
  // A game frame older than stall_after_us() is a stall: the player has not
  // moved since it, so the reading is stamped with the present's time and goes
  // out as a still sample (velocity 0). The others then interpolate to a stop
  // at the frame's place instead of carrying the puppet on by its last velocity
  // for up to Settings::extrapolate_us and pulling it back when the next frame
  // comes (owner rc4: 'target jump 1.0-1.4 m' at 7 m/s = 150 ms of a run).
  std::vector<Outgoing> frame(const std::optional<PlayerReading>& reading,
                              std::uint64_t server_now_us, bool title_up = false,
                              std::uint64_t present_us = 0);
  // How old a game frame may get before it counts as a stall: twice the mean
  // game frame time (a frame's normal jitter stays under it), at least
  // kStallMinUs, at most kFrameAgeMaxUs.
  std::uint64_t stall_after_us() const;
  // puppet-smooth-405-2: stalls over since the last take: `joined` over stall_after_us() but within
  // kStillStallUs (no still sample: the next frame is joined to the last), `stopped` longer (a still sample).
  struct StallCounts {
    std::uint32_t joined = 0;
    std::uint32_t stopped = 0;
    std::uint64_t longest_us = 0;
  };
  StallCounts take_stall_counts() { return std::exchange(stall_counts_, StallCounts{}); }
  std::vector<Outgoing> frame(PlayerReader& reader, std::uint64_t server_now_us) {
    return frame(reader.read(), server_now_us);
  }

  // After a reconnect: send the status and equipment again and start
  // velocity afresh. The sequence keeps counting.
  void reset();

  // The game is held and runs no frame() (the play-test bridge's hold,
  // docs/playtest.md "Frame control"): the last sample sent again with this
  // time and no velocity, once the keep-alive time has passed since it. The
  // others then see a player standing still, not one whose samples stopped:
  // presence fades those out after extrapolate_us + fade_us, and a faded
  // player has no puppet (docs/puppet.md). Nothing while not in play (the
  // last frame() had no reading) or before any sample.
  // frame() after a hold stamps no sample at or before the last held one: its
  // time is the game frame's (now less the frame's age), which can be older
  // than the held sample's, and presence would drop it as too old.
  std::optional<Outgoing> hold(std::uint64_t server_now_us);
  // A reconnect while held (no frame() comes to send them): the status, the
  // equipment and the last sample, as the first frame after a WELCOME sends
  // them. Empty while not in play or before any sample.
  std::vector<Outgoing> hold_reconnected(std::uint64_t server_now_us);

  // The player changed their colour while the game runs (docs/puppet.md,
  // "Changing your colour in the game"): the next frame() sends it in
  // PLAYER_EQUIP. Unset after a colour ("by player number" in the menu):
  // from then on it sends this player's slot colour (protocol::slot_color
  // of set_player_number's number), because an unset colour in PLAYER_EQUIP
  // leaves the others on the old one (protocol::merge_equipment).
  void set_color(std::optional<std::uint32_t> color) {
    if (!color && settings_.color) by_number_ = true;
    if (color) by_number_ = false;
    settings_.color = color;
  }
  // Row 341: the chat box is open with text in it (protocol::status::typing). The next frame() sends the status
  // when this changes it.
  void set_typing(bool typing) { typing_ = typing; }

  // This player's number from the last WELCOME (0 before): the slot colour
  // sent after set_color went back to unset.
  void set_player_number(std::uint8_t number) { player_number_ = number; }

  // Issue #341: the title stay is on (frame()): no samples go out.
  bool title_stay() const { return title_stay_; }

  // The last messages built, for tests and the debug overlay.
  const std::optional<protocol::PlayerSample>& last_sample() const { return last_sent_; }
  std::uint8_t status_flags() const { return flags_; }
  const std::optional<protocol::Equipment>& last_equipment() const { return equipment_sent_; }
  std::uint32_t next_sequence() const { return sequence_; }

  // fix-puppet-menu-stuck-0144: PLAYER_STATUS goes on every change AND again this often while in a session, unchanged.
  // It was a one-shot: a change the others missed (a message refused while they did not know us yet, a presence
  // cleared by their reconnect) kept us "in a menu" (away) on their games until our next change, so their enemies
  // never saw us and stood until hit. Now the state the others hold is at most this old. Two bytes a second.
  static constexpr std::uint64_t kStatusRefreshUs = 1'000'000;

 private:
  bool should_send(const PlayerReading& reading, std::uint64_t now) const;
  std::optional<Vec3> velocity(const PlayerReading& reading, std::uint64_t now) const;

  SamplerSettings settings_;
  bool by_number_ = false;           // set_color went back to unset after a colour
  bool typing_ = false;              // set_typing's
  std::uint8_t player_number_ = 0;   // set_player_number's
  std::uint32_t sequence_ = 0;
  std::uint8_t flags_ = 0;
  bool status_sent_ = false;
  std::uint64_t status_at_us_ = 0;   // fix-puppet-menu-stuck-0144: when PLAYER_STATUS last went (kStatusRefreshUs)
  bool title_stay_ = false;          // issue #341: frame()'s title stay (kept over reset(): the game's, not the link's)
  std::optional<PlayerReading> previous_;   // last frame's reading
  std::uint64_t previous_time_us_ = 0;
  std::optional<protocol::PlayerSample> last_sent_;
  std::optional<protocol::Equipment> equipment_sent_;
  std::uint64_t hold_floor_us_ = 0;  // the last held sample's time: frame() stamps after it
  std::uint64_t last_frame_us_ = 0;  // row 391: the newest game frame's stamp seen
  double frame_period_us_ = 0.0;     // row 391: the mean game frame time
  StallCounts stall_counts_;          // puppet-smooth-405-2
  std::uint64_t stall_frame_us_ = 0;  // the stalled frame (0: none), counted when a newer one comes
  std::uint64_t stall_age_us_ = 0;    // how old it got
};

}  // namespace coop::host
