// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue), phase P1b (design-rogue-arsenal "Phase P1b", section 3 "spawn sync of runner
// bombs", N4): what other screens see of the Effect Runner's MAKE rows, and the one rule that keeps those copies from
// hurting the Link of the game they are in.
//
// - Our own made actors (the director's kRogueKeyBit keys) are shared by the spawn sync like any thrown bomb, bombchu or
//   nut (no new message): CoopSpawn::Sync::SetRunnerMade sends them with object_spawn::effect and removes a bomb as
//   exploded however young. Din's Fire's dome (dins_ember) is already shown as our Link's cast field (row 343,
//   CoopFx_DinFire); the tremor's wave actor (PlayerShockWave) has no model and its ELink user no key (xl.py refs: 0),
//   so others see it through the row's Link-side look (Row::look, ShockWave_Ground on Player_Adult) by LINK_EFFECT.
// - A copy made here of another player's effect actor (its spawn had the bit) is the game's own actor and its blast
//   may hit our Link. N4: such a hit is dropped (PvP off), by the hit record's attacker (never a window: an enemy's
//   hit in the same frames is taken as normal). A copy's blast on our enemies is not our hit (CoopProjectiles::Blasts,
//   as for every bomb copy): no damage event is sent for it.
// No emulator code: tested in tests/lichii/rogue_effects_make_test.cpp.
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <set>
#include <vector>

namespace CoopRogueMake {

// Design N4: whether the Life step drops `sum` on a Life component. `our_link`: it is our own Link's; `by_effect_copy`:
// the hit record's attacker is a live copy of another player's effect actor.
bool DropOnOurLink(bool our_link, bool by_effect_copy, bool pvp, std::int32_t sum);

// The live copies of other players' effect actors here (the spawn glue sets them each walk; the Life step reads).
class EffectCopies {
public:
    static constexpr std::size_t kKeepDropped = 32;  // drops waiting for the log line (more: counted only)

    void Set(std::set<std::uint64_t> addresses);
    bool Any() const { return any_.load(std::memory_order_acquire); }
    bool Holds(std::uint64_t actor) const;
    void NoteDropped(std::int32_t sum);
    std::vector<std::int32_t> TakeDropped();

private:
    mutable std::mutex mutex_;
    std::set<std::uint64_t> addresses_;
    std::vector<std::int32_t> dropped_;
    std::atomic<bool> any_{false};
};

EffectCopies& TheEffectCopies();

}  // namespace CoopRogueMake
