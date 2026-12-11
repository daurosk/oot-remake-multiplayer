#pragma once

// Fix-twinrova-0140: an actor's Mirror Shield state, read the way the game's own main+0x3062350 reads it (the one
// function the AI query QueryKotakeKoumeGetBattleTargetMirrorShieldState calls, main+0x2a455e0 +0x68; Twinrova's
// battle manager waits on it after a shield blast). Header-only: the host's PlayerReader (the state each player sends
// in PLAYER_SAMPLE component 11) and the module's wrap HOS_COOP_WRAP_BOSS_SHIELD (hookshot/src/hos_coop_boss_shield.h:
// which actor the manager targets) use it with their own reads. docs/dungeons-boss.md, "Mirror Shield state".
//
// read(address, out, size) -> bool, false when any byte cannot be read. Nothing is written.

#include <cstddef>
#include <cstdint>
#include <optional>

namespace coop::host::mirror_shield {

// A link to an actor (the game's resolve main+0x379ca0): u32 +0x10 its id (~0: empty) and +0x8 the holder; the
// holder's u32 +0x48 must be that id (an old link to a reused holder does not resolve), [holder + 0x40] the actor.
// The resolve refuses an actor whose u32 state +0x2c is 7 to 11 (going away).
inline constexpr std::uint64_t kLinkHolder = 0x8;
inline constexpr std::uint64_t kLinkId = 0x10;
inline constexpr std::uint64_t kHolderActor = 0x40;
inline constexpr std::uint64_t kHolderId = 0x48;
inline constexpr std::uint64_t kActorState = 0x2c;
inline constexpr std::uint32_t kStateGoneFirst = 7;
inline constexpr std::uint32_t kStateGoneLast = 11;
// main+0x3062350: the actor's EquipmentUser [[actor + 0x270] + 0x200], its slot 4 (the shield: the slot's link in
// place at EquipmentUser + 0x20 + 0x18 * 4, main+0x2d0aa20), then the shield's [[shield + 0x270] + 0x3c8]
// (main+0x29c1d50 via main+0xdd5130) and its u32 +0x31c (main+0x2ea9f40). No shield: 0, as the game answers.
inline constexpr std::uint64_t kActorParts = 0x270;
inline constexpr std::uint64_t kPartsEquipmentUser = 0x200;
inline constexpr std::uint64_t kEquipSlots = 0x20;
inline constexpr std::uint64_t kSlotStride = 0x18;
inline constexpr std::uint64_t kShieldSlot = 4;
inline constexpr std::uint64_t kPartsShield = 0x3c8;
inline constexpr std::uint64_t kShieldState = 0x31c;

template <typename Read>
bool read_u64(const Read& read, std::uint64_t address, std::uint64_t& out) {
  return read(address, &out, sizeof out);
}

// The actor the link at `link` resolves to; 0 when empty, stale or going away; nothing when a read failed.
template <typename Read>
std::optional<std::uint64_t> link_actor(const Read& read, std::uint64_t link) {
  if (link == 0) return std::uint64_t{0};
  std::uint32_t id = 0;
  std::uint64_t holder = 0;
  if (!read(link + kLinkId, &id, sizeof id)) return std::nullopt;
  if (id == ~std::uint32_t{0}) return std::uint64_t{0};
  if (!read_u64(read, link + kLinkHolder, holder)) return std::nullopt;
  if (holder == 0) return std::uint64_t{0};
  std::uint32_t holder_id = 0;
  std::uint64_t actor = 0;
  if (!read(holder + kHolderId, &holder_id, sizeof holder_id)) return std::nullopt;
  if (holder_id != id) return std::uint64_t{0};
  if (!read_u64(read, holder + kHolderActor, actor)) return std::nullopt;
  if (actor == 0) return std::uint64_t{0};
  std::uint32_t state = 0;
  if (!read(actor + kActorState, &state, sizeof state)) return std::nullopt;
  if (state >= kStateGoneFirst && state <= kStateGoneLast) return std::uint64_t{0};
  return actor;
}

// The wrap's x0 points at a word holding the target's link pointer (main+0x3062350's `ldr x0, [x0]`).
template <typename Read>
std::optional<std::uint64_t> target_of(const Read& read, std::uint64_t x0) {
  std::uint64_t link = 0;
  if (x0 == 0 || !read_u64(read, x0, link)) return std::nullopt;
  return link_actor(read, link);
}

// fix-twinrova-phase1-stuck-0141: state_of from the actor's component table [actor + 0x270] (what the native guard
// lists for a local co-op seat's Link). 0 with no EquipmentUser or no shield; nothing when a read failed.
template <typename Read>
std::optional<std::uint32_t> state_of_parts(const Read& read, std::uint64_t parts) {
  if (parts == 0) return std::uint32_t{0};
  std::uint64_t equipment = 0;
  if (!read_u64(read, parts + kPartsEquipmentUser, equipment)) return std::nullopt;
  if (equipment == 0) return std::uint32_t{0};
  const auto shield = link_actor(read, equipment + kEquipSlots + kSlotStride * kShieldSlot);
  if (!shield) return std::nullopt;
  if (*shield == 0) return std::uint32_t{0};
  std::uint64_t shield_parts = 0, component = 0;
  if (!read_u64(read, *shield + kActorParts, shield_parts)) return std::nullopt;
  if (shield_parts == 0) return std::uint32_t{0};
  if (!read_u64(read, shield_parts + kPartsShield, component)) return std::nullopt;
  if (component == 0) return std::uint32_t{0};
  std::uint32_t state = 0;
  if (!read(component + kShieldState, &state, sizeof state)) return std::nullopt;
  return state;
}

// The actor's Mirror Shield state as main+0x3062350 returns it: 0 with no actor, no EquipmentUser or no shield;
// nothing when a read failed.
template <typename Read>
std::optional<std::uint32_t> state_of(const Read& read, std::uint64_t actor) {
  if (actor == 0) return std::uint32_t{0};
  std::uint64_t parts = 0;
  if (!read_u64(read, actor + kActorParts, parts)) return std::nullopt;
  return state_of_parts(read, parts);
}

}  // namespace coop::host::mirror_shield
