#pragma once
// Steam ways (design-direct-connection-0144 phase 1): a joined game's two ways to its server, measured. The first way
// is the one it joined by (straight, the join helper, the relay room, the LAN); the Steam way is the guest helper's
// 127.0.0.1 port once it dialled the host over Steam (STEAM_PATH, "OPEN"). Signed probes ("OCM",
// coop/protocol/path_probe.hpp) go on both, 5 a second for the first 5 s of a way, then 1 a second: under 1 KB/s.
// Each way keeps the round trips of its last 10 answers; the game's log gets one "ways" line every 30 s.
// Phase 2 (design 4.1): the session moves to the quicker way and survives losing one. The game asks with a signed "move"
// probe on the way it wants; the server answers "moved" there and sends that way from then on; the game follows on the
// "moved". Both ways are taken on both sides at all times (client.cpp, enet_server.cpp), so nothing is lost in a move.
// Move rule: the other way's median is lower by kBetterMs and by 10 %, for kBetterForUs in a row, and it lost no more
// of its last 10 probes; at most once in kMoveEveryUs. The way in use silent for kSilentUs while the other answers:
// at once. Both silent: nothing (ENet's own rule ends the session). Pure: no socket, no clock of its own.
// Steam first (design-direct-connection-0144 Addendum 0151, owner 12-20: "steam relay the default, the other relay the
// fallback"): a session that joined through our relay (first way "room") moves to the Steam way as soon as it has
// kMinAnswers answers and loses no more than the room, however many ms; back on the room when Steam is silent kSilentUs,
// or loses kSteamLostBack+ of its last 10 while the room loses fewer, or closes; Steam again once it answered
// kBetterForUs in a row losing at most kSteamGoodLost of its last 10, at most one move in kMoveEveryUs. Every other
// first way (straight, punched, LAN, launcher "server") keeps the quicker rule above.
#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "coop/protocol/path_probe.hpp"

namespace coop::net {

class PathPair {
 public:
  enum class Way : std::uint8_t { first = 0, steam = 1 };
  static constexpr std::uint64_t kFastUs = 200'000;      // 5 a second ...
  static constexpr std::uint64_t kFastForUs = 5'000'000;  // ... for the first 5 s of a way
  static constexpr std::uint64_t kSlowUs = 1'000'000;     // then 1 a second
  static constexpr std::uint64_t kLostUs = 2'000'000;     // no answer in 2 s: lost
  static constexpr std::uint64_t kLineUs = 30'000'000;    // the "ways" line
  static constexpr std::size_t kKept = 10;                // round trips kept a way (the median's)
  // THE off switch of phase 2 (design 6): false and nothing ever moves (phase 1: measured and logged only).
  static constexpr bool kMoveOn = true;
  static constexpr std::uint32_t kBetterMs = 5;              // quicker by 5 ms and by 10 % ...
  static constexpr std::uint64_t kBetterForUs = 10'000'000;  // ... for 10 s in a row
  static constexpr std::uint64_t kMoveEveryUs = 30'000'000;  // at most one move in 30 s (no flapping)
  static constexpr std::uint64_t kSilentUs = 2'000'000;      // the way in use silent 2 s, the other answering: move now
  static constexpr std::size_t kMinAnswers = 5;              // a median needs 5 round trips
  static constexpr std::uint64_t kMoveWaitUs = 2'000'000;    // a move the server never confirmed: given up after 2 s
  // Silence needs two asks in a row unanswered past their round trip (2 x median, at least kSilentGraceUs) besides
  // kSilentUs heard nothing: at 1 probe a second one lost probe alone leaves a 2 s gap between answers.
  static constexpr std::uint64_t kSilentGraceUs = 250'000;
  static constexpr std::size_t kSilentMissed = 2;
  // THE off switch of Steam first (Addendum 0151): false and a relay join keeps the quicker rule (0.15.0).
  static constexpr bool kSteamFirst = true;
  static constexpr std::size_t kSteamLostBack = 3;   // Steam lost 3+ of its last 10, the room fewer: back on the room
  static constexpr std::size_t kSteamGoodLost = 1;   // Steam again: at most 1 of its last 10 lost, for kBetterForUs
  // Steam first for a session whose first way is called first_way: only a relay join ("room").
  static bool steam_first_for(const std::string& first_way) { return kSteamFirst && first_way == "room"; }

  struct Probe {
    Way way = Way::first;
    std::array<std::uint8_t, protocol::kPathProbeBytes> bytes{};
  };
  struct WayStats {
    bool open = false;
    std::optional<std::uint32_t> median_ms;   // none: no answer yet
    std::uint64_t sent = 0, answered = 0, lost = 0;
    std::size_t recent_lost = 0;   // of its last 10 probes
  };

  // first_name: how the first way is called in the line ("straight", "room", "LAN", ...).
  // steam_first: the Steam first rule instead of the quicker rule (steam_first_for).
  PathPair(std::uint32_t path, const protocol::PathKey& key, std::string first_name, std::uint64_t now_us,
           bool steam_first = false);

  std::uint32_t path() const { return path_; }
  // The Steam way has a port now (its helper said OPEN), or not any more.
  void set_steam(bool open, std::uint64_t now_us);
  // The probes due now.
  std::vector<Probe> tick(std::uint64_t now_us);
  // A datagram that came on a way: true when it was an answer of this path that was taken.
  bool receive(Way way, std::span<const std::uint8_t> datagram, std::uint64_t now_us);
  WayStats stats(Way way) const;
  // The way the session uses (the server sends on it): first until a "moved" says otherwise; first at once when the
  // Steam way closes. The game sends there (Client::follow_way).
  Way using_way() const { return using_; }
  // A move asked and not answered yet: its way.
  std::optional<Way> moving() const { return moving_ ? std::optional<Way>(moving_->to) : std::nullopt; }
  std::uint64_t moves() const { return moves_; }
  std::uint64_t moves_given_up() const { return moves_given_up_; }
  bool steam_first() const { return steam_first_; }
  // Steam first: the log line of the last change of way, once ("coop: net: Steam way lost: back on room",
  // "coop: net: Steam way good again: using Steam"); none for the first move (text() says "(Steam first)").
  std::optional<std::string> take_news() { return std::exchange(news_, std::nullopt); }
  // The "ways" line when one is due (every 30 s): "coop: net: ways: straight 104 ms, Steam 61 ms: using straight".
  // No address, no Steam id.
  std::optional<std::string> line(std::uint64_t now_us);
  std::string text() const;

 private:
  struct WayState {
    bool open = false;
    std::uint64_t opened_us = 0, next_us = 0;
    std::deque<std::uint32_t> rtt_ms;
    std::deque<bool> recent;            // the last kKept probes: true = lost
    std::uint64_t last_answer_us = 0;   // 0: none yet
    std::uint64_t sent = 0, answered = 0, lost = 0;
  };
  struct Moving {
    Way to;
    std::uint64_t since_us = 0, next_us = 0;
    std::deque<std::uint32_t> serials;   // the move probes sent (a "moved" names one of them)
  };
  struct Out {
    Way way;
    std::uint64_t sent_us;
  };
  static Way other(Way way) { return way == Way::first ? Way::steam : Way::first; }
  static void note(WayState& s, bool lost);
  std::optional<std::uint32_t> median(Way way) const;   // none below kMinAnswers round trips
  void decide(std::uint64_t now_us);
  bool silent(Way way, std::uint64_t now_us) const;   // the way in use: nothing heard (kSilentUs, kSilentMissed)
  void decide_steam_first(std::uint64_t now_us);
  void changed_way(Way to);   // Steam first: the news of a change of way
  void start_move(Way to, std::uint64_t now_us);
  const std::string& name(Way way) const;
  WayState& state(Way way) { return ways_[static_cast<std::size_t>(way)]; }
  const WayState& state(Way way) const { return ways_[static_cast<std::size_t>(way)]; }

  std::uint32_t path_;
  protocol::PathKey key_;
  std::string first_name_;
  std::array<WayState, 2> ways_{};
  std::map<std::uint32_t, Out> out_;   // serial -> its way and when it went
  std::uint32_t serial_ = 0;
  std::uint64_t line_at_us_ = 0;
  Way using_ = Way::first;
  std::uint64_t using_since_us_ = 0;
  std::optional<Moving> moving_;
  std::optional<std::uint64_t> better_since_us_, last_move_us_;
  std::uint64_t moves_ = 0, moves_given_up_ = 0;
  bool steam_first_ = false;
  bool was_on_steam_ = false;   // Steam first: the session was on Steam once (a later move there is "good again")
  std::optional<std::string> news_;
};

}  // namespace coop::net
