// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// design-progress-loss-0152 phase 1: every write of ours that LOWERS a protected value in our game, with its numbers
// and why. Record only: nothing is refused here.
//
// Protected: a count (small keys, tokens, heart pieces), a max-rule number, an any-rule Bool (items, songs, boss key,
// map, compass), a dungeon's floors, a one-time pickup. Never a per-player value (rupees, ammo, life).
//
// ProgressStore wraps the store of the flag watcher's frame, so no write can lower a value unseen: one made with no
// ProgressCause alive is recorded as "no cause". That is the line to look for in a report.
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/host/flags.hpp"
#include "coop/host/map_drop_log.hpp"

namespace coop::host {

enum class DropCause : std::uint8_t {
  none,       // no site named one: a bug, or a site this file does not know
  spend,      // a player's own game lowered a count in play
  group,      // the group's value as another game stated it (FLAG_STATE, FLAG_SET)
  host_load,  // the host's save load (FLAG_RESET)
  join,       // the first snapshot of a connection
  load_back,  // our own load raised it; back to the group's value
  put_back,   // a gain counted twice, a cap, a lent key taken back
};

// Why our writes on this thread are made, while one lives; the innermost wins. Also the reason the map drop log
// notes (MapDropBecause), so a write has one reason.
class ProgressCause {
 public:
  struct Why {
    DropCause cause = DropCause::none;
    std::uint32_t load = 0;             // host_load: the server's number of that load (0: not known)
    std::uint8_t player = 0;            // who (0: not known, or us)
    const char* what = "co-op code";    // static text
  };
  explicit ProgressCause(const Why& why);
  ProgressCause(DropCause cause, const char* what) : ProgressCause(Why{cause, 0, 0, what}) {}
  ~ProgressCause();
  ProgressCause(const ProgressCause&) = delete;
  ProgressCause& operator=(const ProgressCause&) = delete;
  static Why now();

 private:
  Why before_;
  MapDropBecause map_;
};

struct ProgressDrop {
  enum class Window : std::uint8_t { no, open, ending };
  FlagKey key;
  protocol::FlagKind kind = protocol::FlagKind::boolean;
  std::uint32_t before = 0;
  std::uint32_t after = 0;
  ProgressCause::Why why;
  std::optional<bool> host;  // our role; none where it is not known (lent keys)
  std::optional<Window> window;
  bool count = false;
};

// Whether `after` holds less progress than `before`: a Bool off, a lower Int, a floor bit gone.
bool progress_lowered(const protocol::FlagEntry& before, const protocol::FlagEntry& after);

// Whether `key` is a protected value (the list at the top). `pickups`: the one-time pickups.
bool is_progress(FlagStore& store, const FlagKey& key, const std::set<FlagKey>& pickups);

// "ForestTemple.SmallKeyNum", "IsGet.Bow"; an unnamed flag by its hash or 64-bit key.
std::string progress_name(const FlagKey& key);

// "progress: ForestTemple.SmallKeyNum 3 -> 1 (host-load 4: the host's save load; we are a guest; load window: no)"
std::string progress_line(const ProgressDrop& drop);

class ProgressDrops {
 public:
  // Our role and load window, for the drops recorded from here on.
  void set_state(bool host, ProgressDrop::Window window) {
    host_ = host;
    window_ = window;
  }

  // One value of our game went from `before` to `after`. Nothing when it did not go down.
  void record(FlagKey key, const protocol::FlagEntry& before, const protocol::FlagEntry& after, bool count);
  // The same, for a cause that is not the scope's (our own game's spend, seen by the watcher's diff).
  void record(FlagKey key, const protocol::FlagEntry& before, const protocol::FlagEntry& after, bool count,
              const ProgressCause::Why& why);

  // A write that has to wait keeps its cause: the retry, frames later, is made for the same reason.
  void waits(const FlagKey& key) { waiting_[key] = ProgressCause::now(); }
  void landed(const FlagKey& key) { waiting_.erase(key); }
  ProgressCause::Why waited(const FlagKey& key) const;

  // One whole line of our own (the counts at a load, a reset, a join).
  void say(std::string line);
  // A line said as often as it happens (a count found): kMaxNotes a session.
  void note(std::string line);

  // Not taken yet, in order (tests, take_lines).
  const std::vector<ProgressDrop>& drops() const { return drops_; }
  // The log lines since the last call. Values put back after our own load are one summary line per load window
  // (hundreds of flags), counts always a line each; the other causes kMaxLines values a call, then a summary.
  std::vector<std::string> take_lines();

  static constexpr std::size_t kMaxLines = 64;
  static constexpr std::size_t kMaxKept = 4096;  // drops kept while nobody takes them
  static constexpr int kMaxNotes = 400;
  static constexpr int kMaxSame = 20;            // lines of one value for one cause, until the next say()

 private:
  bool host_ = false;
  ProgressDrop::Window window_ = ProgressDrop::Window::no;
  std::vector<ProgressDrop> drops_;
  std::size_t lost_ = 0;  // past kMaxKept
  std::vector<std::string> lines_;
  std::map<FlagKey, ProgressCause::Why> waiting_;
  std::map<std::pair<FlagKey, DropCause>, int> same_;
  int notes_ = 0;
  std::size_t load_backs_ = 0;  // this load window's
  std::string load_back_names_;
};

// The watcher's view of its store for one frame: all passes through, and a write that lowered a protected value is
// recorded with the cause alive then. `pickups`: the watcher's one-time pickups.
class ProgressStore final : public FlagStore {
 public:
  ProgressStore(FlagStore& inner, ProgressDrops& drops, const std::set<FlagKey>& pickups)
      : inner_(inner), drops_(drops), pickups_(pickups) {}

  std::optional<protocol::FlagEntry> read(FlagKey key) override { return inner_.read(key); }
  bool write(const protocol::FlagEntry& entry) override;
  bool write_exact(const protocol::FlagEntry& entry) override;
  bool write_load_back(const protocol::FlagEntry& entry) override;
  bool is_count(FlagKey key) override { return inner_.is_count(key); }
  bool is_max(FlagKey key) override { return inner_.is_max(key); }
  bool holds(FlagKey key) override { return inner_.holds(key); }
  bool holds_exact(const protocol::FlagEntry& entry) override { return inner_.holds_exact(entry); }
  const char* refusal() override { return inner_.refusal(); }  // row 2207
  bool busy(FlagKey key) override { return inner_.busy(key); }
  Known known(FlagKey key) override { return inner_.known(key); }
  bool is_one_way(FlagKey key) override { return inner_.is_one_way(key); }

 private:
  template <typename Write>
  bool gate(const protocol::FlagEntry& entry, Write write);

  FlagStore& inner_;
  ProgressDrops& drops_;
  const std::set<FlagKey>& pickups_;
};

}  // namespace coop::host
