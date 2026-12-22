#pragma once

// Shared world flags, the game side (plan stage 1 step 4, docs/host.md).
// What the emulator gives us (FlagStore), the flag name hash, and the list of
// flags that are shared (SharedFlags). No game data here: the list comes from
// a file the user supplies.

#include <compare>
#include <cstdint>
#include <functional>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages/flags.hpp"

namespace coop::host {

// The hash of a flag's name in the game: Murmur3 x86 32-bit, seed 0 (the
// game's 0x1739e0 with seed 0). The same function the codec uses.
using protocol::flag_hash;

// One flag: its name hash and, for an array flag, the element (0 for a plain
// flag), or a 64-bit key (chests and other placed actors). The key of a
// FlagEntry.
using protocol::FlagKey;
using protocol::FlagKeyKind;

inline FlagKey key_of(const protocol::FlagEntry& entry) { return entry.key; }

// What the emulator (or later the recomp) implements: read and write one flag
// in the running game by its key. The game's own get and set
// functions are not located yet (docs/host.md); until they are, an
// implementation may go through the flag tables in memory.
class FlagStore {
 public:
  virtual ~FlagStore() = default;

  // The flag's current value, with its kind, or nothing when it cannot be
  // read (unknown hash, table not loaded, unmapped memory). Must not throw.
  virtual std::optional<protocol::FlagEntry> read(FlagKey key) = 0;

  // Writes the flag. False when it could not (unknown hash, a kind that does
  // not match the flag, unmapped memory). Must not throw.
  virtual bool write(const protocol::FlagEntry& entry) = 0;

  // True for a count (small keys, Gold Skulltula tokens, heart pieces): an
  // int32 flag whose changes add up (docs/items.md). A player's watcher sends
  // its change of one as a count delta, and write() then takes a
  // FlagKind::count_delta entry and adds it. Default: no counts.
  virtual bool is_count(FlagKey) { return false; }

  // True for a flag merged by the highest value (ItemRule::max: upgrades,
  // PlayerStatus.MaxLife). Every store keeps the higher of its value and one
  // that comes in, so a drop in one game can never win anywhere: the watcher
  // keeps it in that game and sends nothing (issue: the MaxLife echo, where
  // the game wrote its own lower value back, the host answered the higher one
  // and the two went round for ever). Default: none.
  virtual bool is_max(FlagKey) { return false; }

  // True while the game must not take this flag yet (HoldFlagStore): a
  // write of it is refused, and the watcher keeps the value and tries again
  // each frame; the host answers with the value asked. Default: never.
  virtual bool holds(FlagKey) { return false; }

  // True when write_exact() of `entry` is refused by such a hold now: a hold may let some exact writes through (a
  // held key's 0, HoldFlagStore). A store with other stores under it answers for them too. Default: a held key's
  // value other than 0.
  virtual bool holds_exact(const protocol::FlagEntry& entry) { return entry.value != 0 && holds(key_of(entry)); }

  // Row 2207: which layer refused the last write asked of this store, and why, for the log ("" when nothing says).
  // Read right after the refused write. A store with other stores under it passes theirs on. Default: "".
  virtual const char* refusal() { return ""; }

  // True while the game's write queue for this flag has no room for us (the
  // GameFlagStore keeps half of it for the game's own sets, issue 175): a
  // refused write of it is kept and tried again each frame, and the host
  // answers with the value asked, as for holds(). Default: never.
  virtual bool busy(FlagKey) { return false; }

  // Row 1180 (fix-pickup-key-write-loop-0144): whether the game's own table has this flag. no: the table is in and
  // holds no such flag (a 64-bit key the game's list never had), so a write of it can never land: the watcher parks
  // it (FlagWatcher::unknown_keys) instead of trying it each frame, and tries it again when a load window ends.
  // not_yet: the table is not in now (no manager, no records: a boot or a load): a refused write waits, as for
  // busy(), and is not a write failure. Default: yes (nothing to tell).
  enum class Known : std::uint8_t { yes, no, not_yet };
  virtual Known known(FlagKey) { return Known::yes; }

  // True for a Bool the game never takes back once set (a dungeon's map and
  // compass, issue 146): FlagWatcher writes it back to 1 when the game's
  // value drops to 0, at any time, not only after a load. Default: none.
  virtual bool is_one_way(FlagKey) { return false; }

  // Writes the value as it is, with no merging (the host's save load,
  // docs/flags.md "Saves"). Default: write().
  virtual bool write_exact(const protocol::FlagEntry& entry) { return write(entry); }

  // A guest's own save load, the group's value written back (FlagWatcher's load reverts): as write_exact, except
  // that a dungeon's floors (ItemRule::bits) are ORed, never lowered (rows 63/76: the floors a player entered are
  // not taken off its map by its own load). The host's FLAG_RESET and the join snapshot stay exact: the host's save
  // decides (docs/flags.md, "Saves"). Default: write_exact().
  virtual bool write_load_back(const protocol::FlagEntry& entry) { return write_exact(entry); }
};

// A FlagStore that refuses the flags `hold` names for now and passes all
// else to `inner` (issue 129, docs/dungeon.md "Held until the room loads").
// The watcher keeps a refused value and writes it once `hold` lets it, or
// drops it when the game sets the flag itself first.
class HoldFlagStore final : public FlagStore {
 public:
  using Hold = std::function<bool(FlagKey)>;
  HoldFlagStore(FlagStore& inner, Hold hold) : inner_(inner), hold_(std::move(hold)) {}

  std::optional<protocol::FlagEntry> read(FlagKey key) override { return inner_.read(key); }
  bool write(const protocol::FlagEntry& entry) override {
    ours_ = own(key_of(entry));
    return ours_ ? refuse(entry) : inner_.write(entry);
  }
  bool is_count(FlagKey key) override { return inner_.is_count(key); }
  bool is_max(FlagKey key) override { return inner_.is_max(key); }
  bool is_one_way(FlagKey key) override { return inner_.is_one_way(key); }
  // Ours, or a store's under this one (row 2207: LentPouchStore's hold was hidden here, so in the Boss Rush hall
  // each waiting item counted as a write failure every frame, and a host answered a guest's find with its old value).
  bool holds(FlagKey key) override { return own(key) || inner_.holds(key); }
  bool holds_exact(const protocol::FlagEntry& entry) override { return own_exact(entry) || inner_.holds_exact(entry); }
  const char* refusal() override { return ours_ ? "HoldFlagStore: held for now" : inner_.refusal(); }
  bool busy(FlagKey key) override { return inner_.busy(key); }
  Known known(FlagKey key) override { return inner_.known(key); }
  // The host's save load (docs/flags.md, "Saves"): a held 1 still waits, a
  // 0 (the save has not played it) goes through, and so does a max-rule Int
  // no higher than our game's (row 159: a quest step a guest holds while in a
  // dungeon, which the host's save lowers; held, the reset never lowered it).
  bool write_exact(const protocol::FlagEntry& entry) override {
    ours_ = own_exact(entry);
    return ours_ ? refuse(entry) : inner_.write_exact(entry);
  }
  bool write_load_back(const protocol::FlagEntry& entry) override {
    ours_ = entry.value != 0 && own(key_of(entry));
    return ours_ ? refuse(entry) : inner_.write_load_back(entry);
  }

  // A max-rule Int at or below our game's value (unread: not lowering).
  bool lowers(const protocol::FlagEntry& entry) {
    const FlagKey key = key_of(entry);
    if (entry.kind != protocol::FlagKind::int32 || !inner_.is_max(key)) return false;
    const std::optional<protocol::FlagEntry> now = inner_.read(key);
    return now && now->kind == protocol::FlagKind::int32 &&
           static_cast<std::int32_t>(entry.value) <= static_cast<std::int32_t>(now->value);
  }
  // Writes this hold refused so far (not those of a store under it), and their flags (at most 64).
  std::uint64_t held() const { return held_; }
  const std::vector<FlagKey>& held_keys() const { return held_keys_; }

 private:
  bool own(FlagKey key) const { return hold_ && hold_(key); }
  bool own_exact(const protocol::FlagEntry& entry) {
    return entry.value != 0 && own(key_of(entry)) && !lowers(entry);
  }
  bool refuse(const protocol::FlagEntry& entry) {
    ++held_;
    if (held_keys_.size() < 64) held_keys_.push_back(key_of(entry));
    return false;
  }

  FlagStore& inner_;
  Hold hold_;
  bool ours_ = false;  // the last write was refused by this hold (refusal)
  std::uint64_t held_ = 0;
  std::vector<FlagKey> held_keys_;
};

// The flags this session shares, sorted, each once. Loaded from plain text,
// one flag a line:
//
//   # a comment; blank lines are fine
//   SomeFlagName          a name, hashed with flag_hash, index 0
//   0x15b67d0e            a hash, 0x and 1 to 8 hex digits
//   SomeArrayFlag 3       one element of an array flag
//   SomeArrayFlag 0-7     elements 0 to 7
//   key64:0x2fa4c1d09b7e6a35   a 64-bit-key flag, 1 to 16 hex digits
//   key64:3433081917669272117  the same key in decimal, as Banc files give it
//
// A name is printable ASCII with no spaces. A token of 0x and hex digits only
// is always read as a hash, and one that starts with key64: always as a
// 64-bit key (in the game's one Bool64bitKey table).
//
// Only persistent 64-bit keys belong in the list: ResetTypeValue 24 in the
// game's flag list (chests). Pots and enemies (88, 280) reset on a scene
// change; shared, one player's broken pot would break for everyone
// (docs/flags.md). The exception goes one way (FlagWatcher::share_one_way):
// CoopDungeon::LiveKeys.
class SharedFlags {
 public:
  // Most flags one list may hold; a longer list is refused.
  static constexpr std::size_t kMaxFlags = 1u << 20;

  SharedFlags() = default;
  explicit SharedFlags(std::vector<FlagKey> keys);

  // Nothing on a bad line; `error`, when given, then says which and why.
  static std::optional<SharedFlags> parse(std::string_view text,
                                          std::string* error = nullptr);
  static std::optional<SharedFlags> load(const std::filesystem::path& path,
                                         std::string* error = nullptr);

  bool contains(FlagKey key) const;
  // Adds one key at run time (a one-time pickup seen in the game). False when
  // it was there already or the list is full.
  bool add(FlagKey key);
  // Takes one key off at run time (FlagWatcher::keep_local). False when it was not there.
  bool remove(FlagKey key);
  const std::vector<FlagKey>& keys() const { return keys_; }
  std::size_t size() const { return keys_.size(); }
  bool empty() const { return keys_.empty(); }

 private:
  std::vector<FlagKey> keys_;  // sorted, unique
};

}  // namespace coop::host
