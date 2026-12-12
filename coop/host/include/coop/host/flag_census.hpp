#pragma once
// The flag census (reports/design-flag-census-0142.md, phase 1): which flags the game wrote that no list of ours
// has. The game's write queues already come to us as events (game_flag_events.hpp, coop_flag_native.h Feed); the
// watcher drops a key on no list (FlagWatcher::game_wrote). The census counts those dropped writes instead, in a
// bounded table, and only logs them: nothing is sent, nothing is written into the game, no list changes. Lists then
// grow from facts (phase 2/3), each row classed by hand (shared or one player's own).
//
// - A write on a list (FlagWatcher::listed: shared, pickups, one-way, kept local ...) is not counted.
// - A write inside a load window is not counted: a load writes thousands (docs/flags.md).
// - The table holds kKeys keys. When it is full a new key takes the place of the least written one, so the most
//   written stay (the problem a player sees is a flag the game writes, not one written once at a load).
// - take_line(): one line naming the keys new since the last line (at most kNewPerLine), or nothing when none came.
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/host/flags.hpp"
#include "coop/host/game_flag_events.hpp"

namespace coop::host {

class FlagCensus {
 public:
  static constexpr std::size_t kKeys = 256;
  static constexpr std::size_t kNewPerLine = 8;
  static constexpr std::size_t kTopAtEnd = 8;

  struct Entry {
    GameFlagWrite last;       // the last write (type, id, value)
    std::uint64_t writes = 0;
    std::string scene;        // the scene at the first write
    std::uint64_t order = 0;  // when it came in (ties of eviction: the oldest goes)
  };

  // One write of the game. `listed`: a list of ours has its key; `loading`: a load window is open.
  void note(const GameFlagWrite& write, bool listed, bool loading, std::string_view scene);

  // The text after "coop: flags: census: " when keys came since the last line; marks them told.
  std::optional<std::string> take_line();
  // The session's last line (its end): the totals and the most written keys; nothing when none was counted.
  std::optional<std::string> end_line() const;

  std::size_t keys() const { return table_.size(); }
  std::uint64_t writes() const { return writes_; }
  std::uint64_t evicted() const { return evicted_; }
  std::uint64_t in_loads() const { return in_loads_; }
  const Entry* find(FlagKey key) const;

  // "Bool", "Int", ... as the line prints them; the value as the line prints it.
  static const char* type_name(GameFlagType type);
  static std::string describe(const Entry& e);

 private:
  std::string totals() const;

  std::map<FlagKey, Entry> table_;
  std::vector<FlagKey> fresh_;   // keys not told yet, in order
  std::uint64_t writes_ = 0;     // counted writes (keys on no list, outside loads)
  std::uint64_t evicted_ = 0;    // keys that lost their place to a new one (table full)
  std::uint64_t in_loads_ = 0;   // writes on no list inside a load window (not counted)
  std::uint64_t order_ = 0;
};

}  // namespace coop::host
