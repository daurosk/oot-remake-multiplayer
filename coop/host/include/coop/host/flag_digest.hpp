#pragma once
// Flag heal: the digest, its compare and the heal (design-flag-heal-0142; docs/flags.md, "Flag heal").
//
// Every 15 s while settled the host's game folds its shared flags that only ever go up for the group (one-time
// pickups, up-only gates, items of the any and max rules: FlagWatcher::digest_class) into 64 buckets, each the XOR
// of one 32-bit hash per such flag whose value is not 0, and sends it as FLAG_DIGEST. Each guest folds its own game
// the same way when one comes and compares. A bucket held on either side (a key kept lower on purpose:
// FlagWatcher::digest_held) is not compared and its mark is cleared. A bucket that differs in two digests in a row,
// with neither side's value changed between them (so nothing was in flight), is a finding. Probe mode only logs it.
// Heal mode (the default) asks the host for it (FLAG_DIGEST_ASK, at most kTries a bucket a session); the host
// answers with a plain FLAG_STATE of that bucket's flags, which every guest applies through the watcher's normal
// FLAG_STATE path (it only raises a monotone value). A key where the guest is still higher than the host's answer is
// a finding ("guest ahead"): logged once, never sent; from then on that bucket is folded with the host's value for
// it (until either value changes). A heal never sends anything upward. Solo (co-op idle): no session, nothing runs.

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "coop/host/flag_watcher.hpp"
#include "coop/host/flags.hpp"
#include "coop/protocol/messages/flags.hpp"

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
  // Every readable key of the bucket with its value (0 too): the host's answer, and a guest's heal check.
  std::array<std::vector<protocol::FlagEntry>, kDigestBuckets> keys;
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

// LICHII_COOP_FLAG_HEAL: "0" off; "probe" compares and logs only; anything else, or not set, heal (the default).
enum class FlagHealMode : std::uint8_t { off, probe, heal };
FlagHealMode flag_heal_mode(const char* env);

// LICHII_COOP_TEST_DROP_FLAG (the owner's check): the item flags whose game name holds this text (any case), e.g.
// "Item_NayruLove". A guest ignores the first FLAG_STATE that carries one of them, once. Empty: none.
std::vector<FlagKey> test_drop_keys(const char* env);

// What one FlagHeal::frame() hands the session to send.
struct FlagHealStep {
  std::optional<protocol::FlagDigest> digest;    // host: the digest
  std::optional<protocol::FlagDigestAsk> ask;    // guest: the buckets to ask for
  std::vector<protocol::FlagEntry> answer;       // host: the asked buckets' flags, sent as FLAG_STATE
  explicit operator bool() const { return digest || ask || !answer.empty(); }
};

class FlagHeal {
 public:
  static constexpr std::uint64_t kEveryUs = 15'000'000;      // the host's digest
  static constexpr std::uint64_t kSettledUs = 3'000'000;     // settled this long before one is sent or compared
  static constexpr std::uint64_t kEqualLineUs = 60'000'000;  // "digests equal" at most once a minute
  static constexpr std::uint64_t kAskEveryUs = 10'000'000;   // the server's limit per guest (FLAG_DIGEST_ASK)
  static constexpr int kTries = 3;                           // asks per bucket a session, then one line
  static constexpr std::size_t kAnsweredMax = 4096;          // host values kept for asked buckets

  explicit FlagHeal(FlagHealMode mode = FlagHealMode::probe) : mode_(mode) {}
  FlagHealMode mode() const { return mode_; }

  // A new connection or a host change: marks, asks, tries, findings and the timers start again.
  void reset();
  // Guest: the host's digest (the newest is kept; compared at the next settled frame).
  void receive(const protocol::FlagDigest& digest);
  // Host: a guest's ask (answered at the next settled frame, from our game as it is then).
  void asked(const protocol::FlagDigestAsk& ask);
  // Guest: a FLAG_STATE (or the host's FLAG_RESET) that came, before the watcher applies it: the host's values of
  // asked buckets' keys, and the end of a guest-ahead fold whose host value it moves.
  void note_state(const std::vector<protocol::FlagEntry>& flags);

  // One frame. `settled`: connected, not in a load window or its settle frames, no join snapshot held, no table
  // owed. A frame that is not clears the marks (a FLAG_RESET, a load, a join: nothing carries over) and drops the
  // host's digest waiting. Host: the digest to send when due. Guest: compares the host's digest once it has been
  // settled kSettledUs, and (heal) asks. Host: also answers the asks that came. Lines for the log go to `lines`.
  FlagHealStep frame(const FlagWatcher& watcher, FlagStore& store, bool hosting, bool settled, std::uint64_t now_us,
                     std::vector<std::string>& lines);

  struct Result {
    bool list_differs = false;
    std::uint64_t held = 0;    // not compared: held on either side
    std::uint64_t differ = 0;  // differ now
    std::uint64_t twice = 0;   // differ now and in the last digest, neither side changed between
    std::vector<std::uint8_t> ask;  // heal: the buckets to ask for now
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
  // An ask out for a bucket: our values then (a heal is a key that changed to the host's value).
  struct Asked {
    std::vector<protocol::FlagEntry> ours;
  };
  // Guest ahead: our value kept above the host's answered one; the bucket is folded with the host's.
  struct Ahead {
    protocol::FlagEntry ours;
    protocol::FlagEntry host;
  };
  void fold_ahead(DigestFold& ours);
  void check_asked(const protocol::FlagDigest& host, DigestFold& ours, std::vector<std::string>& lines);

  FlagHealMode mode_;
  std::array<std::optional<Mark>, kDigestBuckets> marks_{};
  std::optional<protocol::FlagDigest> waiting_;  // guest: the host's newest, not compared yet
  std::uint64_t settled_since_us_ = 0;           // 0: not settled
  std::uint64_t sent_us_ = 0;                    // host: the last digest's time
  std::uint64_t equal_told_us_ = 0;
  bool sending_told_ = false;
  std::optional<std::pair<std::uint32_t, std::uint32_t>> list_told_;  // the host's id and ours, said once
  // Guest (heal).
  std::array<std::optional<Asked>, kDigestBuckets> asked_{};
  std::array<int, kDigestBuckets> tries_{};
  std::uint64_t given_up_ = 0;                   // buckets past kTries (said once)
  std::uint64_t writing_ = 0;                    // answered buckets whose heal is still being written (check_asked)
  std::uint64_t ask_us_ = 0;                     // the last ask's time
  std::map<FlagKey, protocol::FlagEntry> answered_;  // the host's values of asked buckets' keys
  std::map<FlagKey, Ahead> ahead_;
  std::set<FlagKey> ahead_told_;
  // Host: buckets asked for, by list id.
  std::optional<std::pair<std::uint32_t, std::uint64_t>> asks_;
};

}  // namespace coop::host
