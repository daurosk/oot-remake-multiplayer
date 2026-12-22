#pragma once
// The game's own flag store (gmd::GameDataMgr), read and written over guest
// memory. Layout and functions: docs/flags.md. Bool, Int and UInt flags by name
// hash, and the 64-bit-key flags (chests and other placed actors, keyed by the
// placement's 64-bit hash).
//
// Writes go into the game's own write queues, as the game's setters do, so
// the game applies them on its next GameData update with its own bookkeeping
// (saved copy, save-file mask). Reads see a queued write that is not applied
// yet, as the game's 0x20fd90 does.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <span>

#include "coop/host/flags.hpp"
#include "coop/host/game_memory.hpp"

namespace coop::host {

class GameFlagCalls;
enum class GameFlagType : std::uint8_t;

// Guest memory that can also be written. The emulator implements it.
class WritableGameMemory : public GameMemory {
 public:
  // Copies `data` to guest address `address`. False when any byte cannot be
  // written. Must not throw.
  virtual bool write(std::uint64_t address, std::span<const std::uint8_t> data) = 0;
  // Atomically: when the u32 at `address` equals `expected`, stores
  // `desired`. Returns the value that was there (equal to `expected` on
  // success), nothing when it cannot be accessed. The game's threads use
  // AArch64 CAS on the same words, so this must be atomic against them (or
  // run while the guest is paused).
  virtual std::optional<std::uint32_t> compare_exchange_u32(std::uint64_t address,
                                                            std::uint32_t expected,
                                                            std::uint32_t desired) = 0;
};

// Reads and writes flags in the running game. Holds no state: every call
// follows the manager pointer again, so it is safe across scene changes and
// before the GameData module is up (calls then fail).
class GameFlags {
 public:
  explicit GameFlags(GameMemory& memory) : memory_(memory) {}

  // The flag's value, or nothing when the manager is not up, the hash is not
  // in that table, or memory cannot be read. Hash 0 is never a flag.
  std::optional<bool> get_bool(std::uint32_t hash);
  std::optional<std::int32_t> get_int(std::uint32_t hash);
  // An Int's value in its table entry only (+0x1c, as the game's getter
  // 0x837070 reads it): not a write of ours still waiting in the call list
  // or the queue. Nothing as get_int.
  std::optional<std::int32_t> get_int_live(std::uint32_t hash);
  // Where a Bool's live byte is (its table entry +0x16, what the game's getters 0x833920 and the struct getter
  // 0x179f70 read), or nullopt when the flag is unknown. Not its saved copy (+0x17) nor the queue: a byte written
  // there is seen by the game's getters at once and never reaches the save (docs/flags.md). Looks G3 (coop_puppet).
  std::optional<std::uint64_t> bool_live_address(std::uint32_t hash);
  // Row 529 (reports/design-fix-522.md 4d): why bool_live_address(hash) gave nothing, for one log line (no
  // behaviour): `manager <0|addr>, Bool table cap <n> count <n>, probe: <empty slot|index out of range|entries 0|...>`.
  std::string bool_live_why(std::uint32_t hash);
  // A UInt flag (type 20; 0x57a4e0 reads it, 0x57af30 sets it). A hash only in
  // the game's fallback UInt table (M + 0x800, not read) is not found.
  std::optional<std::uint32_t> get_uint(std::uint32_t hash);
  // A Float flag (PlayerStatus.DiveDepth).
  std::optional<float> get_float(std::uint32_t hash);
  // An Enum flag (type 6; 0x7e73d0 reads it, 0x3e0980 sets it): the value is
  // the flag_hash of the value's name (PlayerStatus.AssignableItem.Adult:
  // "Bow" is flag_hash("Bow")).
  std::optional<std::uint32_t> get_enum(std::uint32_t hash);
  // A 64-bit-key flag (Bool64bitKey). A key not in the table is nothing,
  // not false: the table holds every key the game knows.
  std::optional<bool> get_key64(std::uint64_t key);
  // Element `index` of a BoolArray flag. Read only.
  std::optional<bool> get_bool_array(std::uint32_t hash, std::uint32_t index);
  // A String64 flag (for example PlayerStatus.EquipWeapon, an actor name).
  // From the table as 0x3758110 reads it, but a write of ours still waiting
  // for the game's setter or in its queue first (as the other getters).
  // Nothing when the text is not 0-terminated within its buffer or not
  // printable ASCII.
  std::optional<std::string> get_string64(std::uint32_t hash);
  // Element `index` of a String64Array flag (row 294: OwnedHorseList.ActorName, the save's own
  // horses). The live array, but a write of ours still in the game's queue first. Nothing past the
  // array's count, or as get_string64.
  std::optional<std::string> get_string64_array(std::uint32_t hash, std::uint32_t index);

  // Queues a write as the game's setter does. False when the flag is
  // unknown, the queue is full, the game applied the queue while this was
  // being written (try again next frame), or memory fails.
  static bool set_bool(WritableGameMemory& memory, std::uint32_t hash, bool value);
  static bool set_int(WritableGameMemory& memory, std::uint32_t hash, std::int32_t value);
  static bool set_uint(WritableGameMemory& memory, std::uint32_t hash, std::uint32_t value);
  static bool set_float(WritableGameMemory& memory, std::uint32_t hash, float value);
  static bool set_enum(WritableGameMemory& memory, std::uint32_t hash, std::uint32_t value);
  static bool set_key64(WritableGameMemory& memory, std::uint64_t key, bool value);
  // Row 1180: whether the game's 64-bit key list holds `key` (FlagStore::Known: not_yet while the list is not in),
  // and how many records the list has (nothing while it is not in), for the log's 'why'.
  static FlagStore::Known key64_known(GameMemory& memory, std::uint64_t key);
  static std::optional<std::uint32_t> key64_records(GameMemory& memory);
  // A String64 (at most 63 bytes of printable ASCII), as the game's push
  // f_710376b9b0 queues it: the applier then writes the live text and the
  // saved copy, so it lasts through loads and saves (issue 57: the equipped
  // ocarina written by set_string64_now went back to "" at each scene load).
  static bool set_string64(WritableGameMemory& memory, std::uint32_t hash, std::string_view text);

  // Test only (tools/autotest warp): writes a String64 flag's text straight
  // into its buffer, 0-terminated, without the game's queue, so the live
  // value changes at once. False when the flag is unknown or the text does
  // not fit (at most 63 bytes, printable ASCII).
  // Row 294: element `index` of a String64Array (at most 63 bytes of printable ASCII), queued as the game's
  // setter 0x3759470 queues it (M + 0x690 / 0x698 / 0x6a0, docs/flags.md); the applier then writes the live
  // element and the saved copy, as for the game's own writes. Always the queue, also on Hookshot (the CAS is the
  // game's own protocol: CoopRuntime::Cas32). False when the flag is unknown, the index is past the live count,
  // the text does not fit, or the queue has no room for us.
  static bool set_string64_array(WritableGameMemory& memory, std::uint32_t hash, std::uint32_t index,
                                 std::string_view text);

  static bool set_string64_now(WritableGameMemory& memory, std::uint32_t hash,
                               std::string_view text);

  // Writes an Int's value straight into its table entry (the live value at
  // +0x1c), without the game's queue, so the game's getter reads it from
  // this moment. Only for a value the game must see before its next queue
  // pass (the Character Select pick at a save load, coop_char_ages.h). It
  // skips what the applier does (a saved copy if the Int has one, the
  // save-file mask, the change ring: docs/flags.md), so the caller queues
  // the same value with set_int after it. False when the flag is unknown or
  // memory fails.
  static bool set_int_now(WritableGameMemory& memory, std::uint32_t hash, std::int32_t value);

  // From now on the setters above hand each write to `calls` (which the
  // game's calc thread empties into the game's own setter functions,
  // game_flag_events.hpp) and write nothing into the game's queues; the
  // getters see a write that still waits there. nullptr: the queues again.
  // `calls` must outlive its use. Set once at start, before any flag call.
  static void use_calls(GameFlagCalls* calls);
  // Row 238: called after each Int write set_int queued (any thread, with
  // the hash and value), so the hook can ask the game to show it (the HUD
  // gauges take Life / MaxLife / MP in only on their refresh,
  // coop_life_gauge.h). nullptr: none. Set once at start.
  using IntWritten = void (*)(std::uint32_t hash, std::int32_t value);
  static void on_int_written(IntWritten callback);
  // True while the game's write queue of this type has room for one of our
  // writes (half of it stays the game's own, as with the queue writes): only
  // then may the game's setter be called for us, as the game's own setters
  // stop the game on a full queue (0x34fc280).
  static bool setter_has_room(GameMemory& memory, GameFlagType type);
  // The manager (gmd::GameDataMgr), nothing before it is up.
  static std::optional<std::uint64_t> manager_address(GameMemory& memory);

  // Which typed table (the save type ids, 0 to 25) holds `hash`, for finding
  // a flag's type. Nothing when none does.
  std::optional<int> find_type(std::uint32_t hash);

  // The sizes (slots) of the write queues our sets use: Bool, Int, UInt, Enum
  // and 64-bit keys. Half of each is ours (issue 175); a queue of fewer than
  // 2 slots gets no write of ours. Nothing before the manager is up.
  struct QueueSizes {
    std::uint32_t boolean = 0, int32 = 0, uint32 = 0, enumeration = 0, key64 = 0;
  };
  std::optional<QueueSizes> queue_sizes();

 private:
  GameMemory& memory_;
};

// FlagStore over the game's tables, for FlagWatcher. A named key with index
// 0: a Bool flag (kind boolean) or else an Int flag (kind int32). Index > 0:
// an element of a BoolArray flag, read only. A key64 key: a Bool64bitKey
// flag (kind boolean) in table 0, the game's one table; any other table is
// unknown.
class GameFlagStore final : public FlagStore {
 public:
  explicit GameFlagStore(WritableGameMemory& memory) : memory_(memory) {}
  std::optional<protocol::FlagEntry> read(FlagKey key) override;
  bool write(const protocol::FlagEntry& entry) override;
  // The queue this flag's writes go to has half its slots taken or more.
  bool busy(FlagKey key) override;
  // Row 1180: a 64-bit key the game's sorted key list (M + 0xc58 count, M + 0xc60 records) has not (no), the list
  // not in (not_yet), else yes. Named flags: yes.
  Known known(FlagKey key) override;
  const char* refusal() override { return why_; }  // row 2207

 private:
  WritableGameMemory& memory_;
  const char* why_ = "";  // the last write's refusal
};

}  // namespace coop::host
