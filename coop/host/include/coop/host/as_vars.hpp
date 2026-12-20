#pragma once

// Row 307: our Link's AS variables (the 'Move' command's walk/run blend reads them), read from guest memory with
// no game call. A port of the game's own code (main, ARM64; reports/puppet-run-307-5.md):
//   the AS instance (actor +0x270 > +0x40 > +0x18 > +0x18 > +0x40), vtable main+0x4c29818;
//   name -> handle: vt+0x2f8 = 0x37b9e80 (floats), vt+0x300 = 0x37ba140 (bools), a search of the AS resource's
//   name table; the value's address: vt+0x138 = 0x37ba6f0 (floats), vt+0x140 = 0x37ba7a0 (bools), which vt+0x1e0 /
//   vt+0x1e8 read. Each step checks that the vtable entry is that default function; a class that overrides it gives
//   nothing (its code is not ported).

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "coop/host/game_memory.hpp"
#include "coop/protocol/messages/player.hpp"

namespace coop::host {

namespace as_addr {
// main+ offsets of the game's functions named above.
inline constexpr std::uint64_t kF32Handle = 0x37b9e80;
inline constexpr std::uint64_t kBoolHandle = 0x37ba140;
inline constexpr std::uint64_t kF32HandleTable = 0x37bd980;   // the resource's vt+0x130 default
inline constexpr std::uint64_t kBoolHandleTable = 0x37bdbd0;  // the resource's vt+0x170 default
inline constexpr std::uint64_t kF32Address = 0x37ba6f0;
inline constexpr std::uint64_t kBoolAddress = 0x37ba7a0;
inline constexpr std::uint64_t kF32Get = 0x37bb3e0;
// Row 324, the s32 ones (read from dump/main.plain, where file offset = main + 0x100; the AS vtable is at
// main+0x4c27a68, the resource's at main+0x4c27e40).
// hold-c (owner rc0130 988aa6111: every s32 lookup ever logged gave -1, 'LiftableType' and 'UsingItem' on a carrier
// too): the name table ([file+0x20]) has six groups of 8 bytes (u16 count, u16 first name): +0x00 the 8-byte ones
// (7 in Player_Child: 'WaitServiceType' is one of them, not an s32), +0x08 the s32 ones (37: WeaponType 1,
// LiftableType 15, UsingItem 23), +0x10 a 4-byte kind with NO names in the Player's AS, +0x18 f32, +0x20 bool,
// +0x28 vectors. Each group has its own AS vtable slots, 8 apart, and resource slots, 0x40 apart. The slots here
// were the +0x10 group's (vt+0x2f0/0x130/0x1d8/0x78, values at [AS+0x20]): a group without names. The s32 group:
// vt+0x2e8 = 0x37b98e0 (the resource's vt+0xb0, default 0x37bd4e0: u16 count at +0x08, first at +0x0a);
// vt+0x128 = 0x37ba5e0 (address: source [AS+0xf8] flags +0x78/+0x80, values +0x68/+0x70; link [AS+0x78];
// bound [AS+0xa8]; own [AS+0x18]); vt+0x1d0 = 0x37bb2c0 (get); vt+0x70 = 0x37b9790 (set: w1 handle, w2 value into
// [AS+0x18], counter [AS+0x48]).
inline constexpr std::uint64_t kS32Handle = 0x37b98e0;
inline constexpr std::uint64_t kS32HandleTable = 0x37bd4e0;  // the resource's vt+0xb0 default
inline constexpr std::uint64_t kS32Address = 0x37ba5e0;
inline constexpr std::uint64_t kS32Get = 0x37bb2c0;
inline constexpr std::uint64_t kVtS32Set = 0x70;
inline constexpr std::uint64_t kVtS32Address = 0x128;
inline constexpr std::uint64_t kVtS32Get = 0x1d0;
inline constexpr std::uint64_t kVtS32Handle = 0x2e8;
inline constexpr std::uint64_t kResourceVtS32Table = 0xb0;
inline constexpr std::uint64_t kS32NameGroup = 0x08;  // in the name table: u16 count, u16 first
inline constexpr std::uint64_t kBoolGet = 0x37bb4c0;
// AS vtable slots (the call sites: 0x2e72e20 name lookups, 0x2e7584c f32 set, 0x2e763b0 bool set,
// 0x2e73684 f32 get, 0x2e75fc8 bool get).
inline constexpr std::uint64_t kVtF32Set = 0x80;
inline constexpr std::uint64_t kVtBoolSet = 0x88;
inline constexpr std::uint64_t kVtF32Address = 0x138;
inline constexpr std::uint64_t kVtBoolAddress = 0x140;
inline constexpr std::uint64_t kVtF32Get = 0x1e0;
inline constexpr std::uint64_t kVtBoolGet = 0x1e8;
inline constexpr std::uint64_t kVtF32Handle = 0x2f8;
inline constexpr std::uint64_t kVtBoolHandle = 0x300;
inline constexpr std::uint64_t kResourceVtF32Table = 0x130;
inline constexpr std::uint64_t kResourceVtBoolTable = 0x170;
// The AS from the controller (the actor's AS walk, addresses.hpp kAsInnerController).
inline constexpr std::uint64_t kControllerAs = 0x40;
}  // namespace as_addr

// The names PLAYER_SAMPLE's AsVars carries: protocol::kAsVarFloatNames and kAsVarBools (one table, messages.hpp).

// Handles found for one AS, kept from frame to frame: the search reads the name table.
struct AsVarsMemo {
  std::uint64_t as = 0;        // the AS the handles are for; 0: none yet
  std::uint64_t resource = 0;  // and its resource ([AS + 0xf0], whose name table they index)
  std::array<std::int32_t, protocol::kAsVarFloatNames.size()> f32{-1, -1, -1};
  std::array<std::int32_t, protocol::kAsVarBools.size()> boolean{-1, -1, -1, -1, -1, -1, -1, -1};
  std::array<std::int32_t, protocol::kAsVarIntNames.size()> s32{-1};  // row 324 (-2: no lookup possible)
  // Row 380: kAsVarMoveFloatNames and kAsVarMoveBools (-1: not in this AS; -2: no lookup possible).
  std::array<std::int32_t, protocol::kAsVarMoveFloatNames.size()> move_f32 = filled<protocol::kAsVarMoveFloatNames.size()>();
  std::array<std::int32_t, protocol::kAsVarMoveBools.size()> move_bool = filled<protocol::kAsVarMoveBools.size()>();

  template <std::size_t N>
  static constexpr std::array<std::int32_t, N> filled() {
    std::array<std::int32_t, N> a{};
    for (auto& h : a) h = -1;
    return a;
  }
};

// Row 324: the AS variable kinds the game's lookups know.
enum class AsVarKind { f32, boolean, s32 };

// The handle the game's vt+0x2f8 (floats) or vt+0x300 (bools) would give for `name`; -1: not in the table.
// Nothing: a read failed, or the AS's class overrides the lookup.
std::optional<std::int32_t> as_var_handle(GameMemory& memory, std::uint64_t as, std::string_view name, bool boolean);
// The same for any kind; AsVarKind::s32 is the game's vt+0x2e8 (row 324, hold-c).
std::optional<std::int32_t> as_var_handle(GameMemory& memory, std::uint64_t as, std::string_view name, AsVarKind kind);
// The value vt+0x1d0 would give for an s32 handle (>= 0). Nothing: a read failed or an override.
std::optional<std::int32_t> as_s32(GameMemory& memory, std::uint64_t as, std::int32_t handle);
// The value vt+0x1e0 / vt+0x1e8 would give for a handle (>= 0). Nothing: a read failed or an override.
std::optional<float> as_f32(GameMemory& memory, std::uint64_t as, std::int32_t handle);
std::optional<bool> as_bool(GameMemory& memory, std::uint64_t as, std::int32_t handle);
// All of them, for the AS at `as`. A missing name sends 0 (false); nothing when a read failed or no name is found.
std::optional<protocol::AsVars> read_as_vars(GameMemory& memory, std::uint64_t as, AsVarsMemo& memo);

}  // namespace coop::host
