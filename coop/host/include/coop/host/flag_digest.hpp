#pragma once
// Flag heal, phase 1: the digest and its compare (design-flag-heal-0142; docs/flags.md, "Flag heal").
//
// Every 15 s while settled the host's game folds its shared flags that only ever go up for the group (one-time
// pickups, up-only gates, items of the any and max rules: FlagWatcher::digest_class) into 64 buckets, each the XOR
// of one 32-bit hash per such flag whose value is not 0, and sends it as FLAG_DIGEST. Each guest folds its own game
// the same way when one comes and compares. A bucket held on either side (a key kept lower on purpose:
// FlagWatcher::digest_held) is not compared and its mark is cleared. A bucket that differs in two digests in a row,
// with neither side's value changed between them (so nothing was in flight), is a finding. Phase 1 (probe) only logs
// it; nothing is asked, written or sent upward. Solo (co-op idle): no session, nothing here runs.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "coop/host/flag_watcher.hpp"
#include "coop/host/flags.hpp"
#include "coop/protocol/messages.hpp"

namespace coop::host {

inline constexpr std::size_t kDigestBuckets = protocol::kFlagDigestBuckets;

// The bucket (0 to 63) of a key, and one flag's 32-bit share of its bucket: fixed functions of the key and the
// value only, so every build folds the same flag the same way. A value of 0 adds nothing (as a key not shared).
std::uint8_t digest_bucket(const FlagKey& key);
std::uint32_t digest_entry(const protocol::FlagEntry& entry);

// One game's fold: the digest, and per bucket its own flags not 0 (the first kDigestKeysShown, for the log).
inline constexpr std::size_t kDigestKeysShown = 4;
struct DigestFold {
  protocol::FlagDigest digest;
  std::array<std::uint16_t, kDigestBuckets> set{};
  std::array<std::vector<protocol::FlagEntry>, kDigestBuckets> shown;
};

// Builds a fold key by key, in the shared list's order (SharedFlags::keys is sorted, so equal lists give equal ids).
class DigestBuilder {
 public:
  // `value`: the game's, nothing when it could not be read (its bucket is held: not compared).
  void add(const FlagKey& key, FlagWatcher::DigestClass cls, bool held,
           const std::optional<protocol::FlagEntry>& value);
  DigestFold done() const;

 private:
  DigestFold fold_;
  std::uint64_t list_ = 0xcbf29ce484222325ull;
  std::uint32_t count_ = 0;
};

// Our game's fold: every shared key of a digest class, read from `store`.
DigestFold fold_digest(const FlagWatcher& watcher, FlagStore& store);

// LICHII_COOP_FLAG_HEAL: "0" off; anything else, or not set, probe (phase 1: compare and log only).
enum class FlagHealMode : std::uint8_t { off, probe };
FlagHealMode flag_heal_mode(const char* env);

class FlagHeal {
 public:
  static constexpr std::uint64_t kEveryUs = 15'000'000;      // the host's digest
  static constexpr std::uint64_t kSettledUs = 3'000'000;     // settled this long before one is sent or compared
  static constexpr std::uint64_t kEqualLineUs = 60'000'000;  // "digests equal" at most once a minute

  explicit FlagHeal(FlagHealMode mode = FlagHealMode::probe) : mode_(mode) {}
  FlagHealMode mode() const { return mode_; }

  // A new connection or a host change: marks, the host's digest not compared yet and the timers start again.
  void reset();
  // Guest: the host's digest (the newest is kept; compared at the next settled frame).
  void receive(const protocol::FlagDigest& digest);

  // One frame. `settled`: connected, not in a load window or its settle frames, no join snapshot held, no table
  // owed. A frame that is not clears the marks (a FLAG_RESET, a load, a join: nothing carries over) and drops the
  // host's digest waiting. Host: the digest to send when due. Guest: compares the host's digest once it has been
  // settled kSettledUs. Lines for the log are added to `lines`.
  std::optional<protocol::FlagDigest> frame(const FlagWatcher& watcher, FlagStore& store, bool hosting, bool settled,
                                            std::uint64_t now_us, std::vector<std::string>& lines);

  struct Result {
    bool list_differs = false;
    std::uint64_t held = 0;    // not compared: held on either side
    std::uint64_t differ = 0;  // differ now
    std::uint64_t twice = 0;   // differ now and in the last digest, neither side changed between
  };
  // The compare alone (frame() calls it; tests too). Marks are kept between calls.
  Result compare(const protocol::FlagDigest& host, const DigestFold& ours, std::uint64_t now_us,
                 std::vector<std::string>& lines);

 private:
  struct Mark {
    std::uint32_t host = 0;
    std::uint32_t ours = 0;
    bool told = false;
  };
  void clear_marks() { marks_.fill(std::nullopt); }

  FlagHealMode mode_;
  std::array<std::optional<Mark>, kDigestBuckets> marks_{};
  std::optional<protocol::FlagDigest> waiting_;  // guest: the host's newest, not compared yet
  std::uint64_t settled_since_us_ = 0;           // 0: not settled
  std::uint64_t sent_us_ = 0;                    // host: the last digest's time
  std::uint64_t equal_told_us_ = 0;
  bool sending_told_ = false;
  std::optional<std::pair<std::uint32_t, std::uint32_t>> list_told_;  // the host's id and ours, said once
};

}  // namespace coop::host
