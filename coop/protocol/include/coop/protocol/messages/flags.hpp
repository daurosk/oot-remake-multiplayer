#pragma once

// Flag and save messages: flag keys and sets, save transfer, flag digests.
// One area of messages.hpp (docs/protocol.md): include the areas a file reads; messages.hpp holds them all
// plus MessageType and the Message variant, so a new message rebuilds only its area's readers and the codec's.

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "coop/protocol/messages/base.hpp"

namespace coop::protocol {

// One shared world flag. Two kinds of key (docs/protocol.md):
// - named: the Murmur3 x86 32-bit hash, seed 0, of the flag's name in the
//   game (flag_hash in codec.hpp), and for an array flag the element in
//   index (0 for a plain flag).
// - key64: a 64-bit-key flag (the game's Bool64bitKey: chests, pots, rupees,
//   Gold Skulltula tokens, enemies), keyed by the placement's 64-bit hash.
//   table names the Bool64bitKey table by its hash; 0 is the game's one
//   table, the only one so far. Always a bool.
// The fields a kind does not use are 0. The value is 4 bytes on the wire,
// read by kind.
enum class FlagKeyKind : std::uint8_t {
  named = 0,
  key64 = 1,
};

struct FlagKey {
  FlagKeyKind kind = FlagKeyKind::named;
  std::uint32_t hash = 0;   // named only
  std::uint16_t index = 0;  // named only
  std::uint64_t key = 0;    // key64 only
  std::uint32_t table = 0;  // key64 only; 0 = the game's one table

  constexpr FlagKey() = default;
  // A named flag.
  constexpr FlagKey(std::uint32_t name_hash, std::uint16_t element)
      : hash(name_hash), index(element) {}
  static constexpr FlagKey key64_flag(std::uint64_t key, std::uint32_t table = 0) {
    FlagKey k;
    k.kind = FlagKeyKind::key64;
    k.key = key;
    k.table = table;
    return k;
  }
  auto operator<=>(const FlagKey&) const = default;
};

enum class FlagKind : std::uint8_t {
  boolean = 0,   // value 0 or 1
  int32 = 1,     // two's complement
  float32 = 2,   // IEEE-754 bits, finite
  uint32 = 3,    // an enum flag's hash, or any other unsigned value
  // A change to a count (small keys, Gold Skulltula tokens, heart pieces),
  // two's complement: +1 got, -1 used. FLAG_DELTA (and FLAG_SET), named keys
  // only; the host adds it to its value and states the int32 total.
  count_delta = 4,
};

struct FlagEntry {
  FlagKey key;
  FlagKind kind = FlagKind::boolean;
  std::uint32_t value = 0;  // raw bits; see FlagKind

  constexpr FlagEntry() = default;
  constexpr FlagEntry(FlagKey k, FlagKind value_kind, std::uint32_t v)
      : key(k), kind(value_kind), value(v) {}
  // A named flag.
  constexpr FlagEntry(std::uint32_t hash, std::uint16_t index, FlagKind value_kind,
                      std::uint32_t v)
      : key(hash, index), kind(value_kind), value(v) {}
  bool operator==(const FlagEntry&) const = default;
};

// The hash of a flag name for FlagEntry: Murmur3 x86 32-bit, seed 0, over the
// name's bytes.
std::uint32_t flag_hash(std::string_view name);

// The rules for one flag entry: a known key kind with only its own fields
// set, a known value kind and a value it allows (a bool 0 or 1, an f32
// finite), and a key64 flag a bool.
bool valid_flag(const FlagEntry& entry);

// Bytes of one flag entry on the wire: u8 key kind, the key (named: u32
// hash, u16 index; key64: u64 key, u32 table), u8 kind, u32 value.
inline constexpr std::size_t kFlagEntrySize = 12;       // named
inline constexpr std::size_t kFlagEntryKey64Size = 18;  // key64
// Most entries one FLAG_SET, FLAG_STATE or FLAG_SNAPSHOT may carry. Keeps a
// message of key64 entries in the u16 body length (3600 x 18 + 5 bytes); a
// larger snapshot is split (split_snapshot).
inline constexpr std::size_t kMaxFlagEntries = 3600;

// FLAG_SET: a player's game changed shared flags. Goes to the server, which
// relays it to the host only. 1 to kMaxFlagEntries entries, each key at most
// once.
struct FlagSet {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::vector<FlagEntry> flags;
  bool operator==(const FlagSet&) const = default;
};

// FLAG_STATE: the host's answer, which every player applies, the host
// included. Sent by the host; the server keeps the values and relays it to
// everyone else. Same rules for the entries as FLAG_SET.
struct FlagState {
  std::uint8_t player_number = kPlayerSelf;  // 0 from the host, 1 to 4 relayed
  std::vector<FlagEntry> flags;
  bool operator==(const FlagState&) const = default;
};

// FLAG_RESET: the host loaded a save. The flags its load changed, as its
// game has them now, 0s included. Sent by the host only; the server keeps
// the values (replacing what it had) and relays it to everyone else, who
// write them exactly: no merging (max, OR) and no one-way rule, so the
// group's state follows the host's save (docs/flags.md, "Saves"). Same
// entries as FLAG_STATE (1 to kMaxFlagEntries, no count deltas); a longer
// reset is several messages in a row.
// FLAG_ORIGIN (server only): the player whose FLAG_SET the server just
// passed to the host. Sent to every other player but the host, before the
// host's FLAG_STATE answer, so a game can say who made the change it gets
// (the chat notices, docs/setup.md). The flags are the FLAG_SET's.
struct FlagOrigin {
  std::uint8_t player_number = kPlayerSelf;  // 1 to 4: who asked
  std::vector<FlagEntry> flags;
  bool operator==(const FlagOrigin&) const = default;
};

struct FlagReset {
  std::uint8_t player_number = kPlayerSelf;  // 0 from the host, 1 to 4 relayed
  std::vector<FlagEntry> flags;
  // design-reset-fence-seq-0144: the server's load number for this message (each part its own, rising); 0 from the
  // host (the server refuses a host's non-zero one and stamps it). A guest's game sends it back as FLAG_LOAD.
  std::uint32_t load = 0;
  bool operator==(const FlagReset&) const = default;
};

// FLAG_LOAD (136, design-reset-fence-seq-0144), channel 1, both ways. From a guest's game: the highest load number of
// the FLAG_RESETs its game has applied, sent in the frame that applied them, before that frame's FLAG_SET; the same
// ordered channel makes every FLAG_SET before it "made before the reset". From the server, once to a joiner before
// its snapshot: the room and the load number it starts at. room: the server session's random id (0 never sent by a
// server).
struct FlagLoad {
  std::uint32_t room = 0;
  std::uint32_t load = 0;
  bool operator==(const FlagLoad&) const = default;
};

// FLAG_DELTA (137, design-progress-loss-0152 phase 3), channel 1: one change to one count (+1 got, -1 used), until it is
// answered. From a player: sent again every 2 s, after a reconnect and to a new host, always with the same numbers. The
// server passes it to the host, whose game adds it once and answers FLAG_DELTA_ACK. stream: the sending game's random
// number for its changes (never 0; player numbers are given again, this is not); seq: rises with each change of the
// stream (never 0); a stream has at most one change of a count on its way, so for each count they come in order.
// load: from a player, the last host save load (FLAG_LOAD's number) its game had when the change was made: one made
// before a load that set the count is not added. Relayed to the host: how many of the host's own FLAG_RESETs the
// server had had, for the same rule about the load on its way meanwhile.
struct FlagDelta {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint64_t stream = 0;
  std::uint32_t seq = 0;
  std::uint32_t load = 0;
  FlagEntry entry{};  // a count_delta
  bool operator==(const FlagDelta&) const = default;
};

// FLAG_DELTA_ACK (138), channel 1: the change is settled (added, or not to be added: made before a save load). From the
// host for `to_player`, before the FLAG_STATE with the new total; the server keeps the number (it answers the same
// change itself from then on) and the total in one step, and passes it on. entry: the count's total, an int32; or a
// count_delta of 0 when the sender has no total for it.
struct FlagDeltaAck {
  std::uint8_t to_player = 1;  // 1 to 16
  std::uint64_t stream = 0;
  std::uint32_t seq = 0;
  FlagEntry entry{};
  bool operator==(const FlagDeltaAck&) const = default;
};

// SAVE_ASK: a guest asks the host for its save (docs/protocol.md, "Save
// transfer"). The server passes it to the host only, with the asker's number.
struct SaveAsk {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a guest, 1 to 4 relayed
  bool operator==(const SaveAsk&) const = default;
};

// SAVE_PART: one part of the host's save (a packed save slot, see
// coop/host/save_transfer.hpp). Every part carries the whole transfer's
// header, so a receiver can check each one alone. Only the host sends it; the
// server passes it to `to_player`, or to every other player for 0.
inline constexpr std::uint32_t kMaxSaveBytes = 1u << 20;  // a slot is about 170 KB
inline constexpr std::size_t kMaxSavePart = 16384;
inline constexpr std::uint16_t kMaxSaveParts =
    static_cast<std::uint16_t>((kMaxSaveBytes + kMaxSavePart - 1) / kMaxSavePart);
enum class SaveReason : std::uint8_t {
  join = 1,       // a guest asked (it joined)
  host_load = 2,  // the host loaded a save: every guest reloads
};
struct SavePart {
  std::uint8_t player_number = kPlayerSelf;  // 0 from the host, 1 to 4 relayed
  std::uint8_t to_player = 0;                // 0: every guest; 1 to 4: that one
  std::uint32_t transfer_id = 0;
  SaveReason reason = SaveReason::join;
  std::uint32_t total_size = 0;  // 1 to kMaxSaveBytes
  std::uint32_t crc32 = 0;       // of all total_size bytes
  std::uint16_t index = 0;       // 0 to count - 1
  std::uint16_t count = 1;       // ceil(total_size / kMaxSavePart)
  std::vector<std::uint8_t> data;  // kMaxSavePart bytes, the last part the rest
  bool operator==(const SavePart&) const = default;
};
// The parts a save of `total_size` bytes has, and part `index`'s size; 0 for
// a size out of range.
std::uint16_t save_part_count(std::uint32_t total_size);
std::size_t save_part_size(std::uint32_t total_size, std::uint16_t index);

// FLAG_SNAPSHOT: every shared flag, in parts 0 to part_count - 1, sent in
// order on the progress channel. The server sends it to a player who joins;
// a new host sends it to the server to start the table. An empty table is
// one part with no entries. 0 to kMaxFlagEntries entries per part, each key
// at most once in a part.
struct FlagSnapshot {
  std::uint16_t part = 0;
  std::uint16_t part_count = 1;  // at least 1, more than part
  std::vector<FlagEntry> flags;
  bool operator==(const FlagSnapshot&) const = default;
};

// FLAG_DIGEST (640, design-flag-heal-0142): the host's shared flags that only go up for the group (one-time
// pickups, up-only gates, items of the any and max rules), folded into kFlagDigestBuckets buckets: each the XOR of
// one 32-bit hash per such flag whose value is not 0 (coop/host/flag_digest.hpp). A guest folds its own game the
// same way and compares; it never sends anything from it but FLAG_DIGEST_ASK. `list_id` and `count`: the hash
// and number of the keys the digest covers, one-time pickups left out (the object walk shares them as seen);
// unequal ids are not compared. `held`: bit b = bucket b holds a key the host keeps lower on purpose now (a
// reset or cap hold, a load window's put-back): that bucket is not compared. Host only, every 15 s while settled;
// the server relays it to every other player with the host's number. An older game skips the type.
inline constexpr std::size_t kFlagDigestBuckets = 64;
struct FlagDigest {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint32_t list_id = 0;
  std::uint16_t count = 0;
  std::uint64_t held = 0;
  std::array<std::uint32_t, kFlagDigestBuckets> buckets{};
  bool operator==(const FlagDigest&) const = default;
};

// FLAG_DIGEST_ASK (641, design-flag-heal-0142 phase 2): a guest asks the host for the flags of buckets that
// differed twice in a row (1 to 64 bucket numbers, each 0 to 63, none twice), for the digest of `list_id`. The
// server relays it to the host only, with the guest's number.
struct FlagDigestAsk {
  std::uint8_t player_number = kPlayerSelf;  // 0 from a client, 1 to 16 relayed
  std::uint32_t list_id = 0;
  std::vector<std::uint8_t> buckets;
  bool operator==(const FlagDigestAsk&) const = default;
};

}  // namespace coop::protocol
