#pragma once
// The Boss Rush hall's lent pouch (design-rush-no-end-0144, P2).
//
// Entering a rematch (EnemyMuseum's statues, the Boss Rush), the game swaps our
// pouch for the rush's lent one, and gives our own back on the way out. Seen
// by the flag watcher, the lent items were our player's new gets: sent, and
// merged by the highest value into every other game for good (a low save got
// Golden Gauntlets or Hover Boots), and written back into our own pouch after
// the way out. LentPouchStore shows the watcher our own pouch instead while we
// are in the hall: for the item flags (game_items.hpp), read() gives the value
// from before the hall and a write is refused with holds() true, so nothing
// lent is ever sent, and what a friend really finds meanwhile waits in the
// watcher and is written once we are out (our own pouch back). All other flags
// pass through.
//
// The hall is the museum included (CoopKillGate::IsHall: the 25 fight stages,
// BossRushIntervalRoom, EnemyMuseum), so both swaps fall inside it whatever
// their event's timing. Our own values are taken when we walk in from a scene
// outside it. Never seen outside (a join, a relaunch or a save load that lands
// inside the hall), they are not known: the item flags then read as nothing
// (neither sent nor taken) until we leave. Not FlagWatcher::set_run (the
// Trial's switch): that drops what comes in, and a friend's real find with it.
//
// Game thread only: frame() once a frame before the watcher, the store inside it.
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop/host/flags.hpp"

namespace coop::host {

class LentPouch {
 public:
  // Item flags (game_items.hpp's item list): named, element 0.
  static bool is_item(FlagKey key);

  // Once a frame, before the watcher. `hall`: our scene is a hall scene;
  // nothing when the scene is unread (a load), which keeps the last answer.
  // `game`: the store below the view, read for our own values when we walk in.
  // Log lines for what changed.
  std::vector<std::string> frame(FlagStore& game, std::optional<bool> hall);

  // A save load (ours, Try Again included): its values may be the hall's.
  // Inside the hall our own values are not known from now on; outside, the
  // next frame that reads a scene outside the hall knows them again.
  void forget();

  bool on() const { return on_; }
  bool known() const { return on_ && known_; }
  // Our own value from before the hall (on and known only).
  std::optional<protocol::FlagEntry> own(FlagKey key) const;

 private:
  bool on_ = false;
  bool known_ = false;
  bool outside_seen_ = false;
  std::map<FlagKey, protocol::FlagEntry> before_;
};

// The flag watcher's view of `inner` (LentPouch above). Everything else passes through.
class LentPouchStore final : public FlagStore {
 public:
  LentPouchStore(FlagStore& inner, const LentPouch& pouch) : inner_(inner), pouch_(pouch) {}

  std::optional<protocol::FlagEntry> read(FlagKey key) override;
  bool write(const protocol::FlagEntry& entry) override;
  bool write_exact(const protocol::FlagEntry& entry) override;
  bool write_load_back(const protocol::FlagEntry& entry) override;
  bool is_count(FlagKey key) override { return inner_.is_count(key); }
  bool is_max(FlagKey key) override { return inner_.is_max(key); }
  bool holds(FlagKey key) override { return lends(key) || inner_.holds(key); }
  // In the hall a 0 waits too (write_exact).
  bool holds_exact(const protocol::FlagEntry& entry) override {
    return lends(key_of(entry)) || inner_.holds_exact(entry);
  }
  const char* refusal() override { return ours_ ? "LentPouchStore: in the Boss Rush hall" : inner_.refusal(); }
  bool busy(FlagKey key) override { return inner_.busy(key); }
  Known known(FlagKey key) override { return inner_.known(key); }
  bool is_one_way(FlagKey key) override { return inner_.is_one_way(key); }

 private:
  bool lends(FlagKey key) const { return pouch_.on() && LentPouch::is_item(key); }
  FlagStore& inner_;
  const LentPouch& pouch_;
  bool ours_ = false;  // the last write was refused for the hall (refusal)
};

}  // namespace coop::host
