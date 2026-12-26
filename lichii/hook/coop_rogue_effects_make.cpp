// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage P1b: the effect copies' rule (coop_rogue_effects_make.h).
#include "coop_rogue_effects_make.h"

#include <utility>

namespace CoopRogueMake {

bool DropOnOurLink(bool our_link, bool by_effect_copy, bool pvp, std::int32_t sum) {
    return our_link && by_effect_copy && !pvp && sum > 0;
}

void EffectCopies::Set(std::set<std::uint64_t> addresses) {
    std::lock_guard lock(mutex_);
    addresses_ = std::move(addresses);
    any_.store(!addresses_.empty(), std::memory_order_release);
}

bool EffectCopies::Holds(std::uint64_t actor) const {
    if (actor == 0 || !Any()) {
        return false;
    }
    std::lock_guard lock(mutex_);
    return addresses_.count(actor) != 0;
}

void EffectCopies::NoteDropped(std::int32_t sum) {
    std::lock_guard lock(mutex_);
    if (dropped_.size() < kKeepDropped) {
        dropped_.push_back(sum);
    }
}

std::vector<std::int32_t> EffectCopies::TakeDropped() {
    std::lock_guard lock(mutex_);
    return std::exchange(dropped_, {});
}

BlastShield& TheBlastShield() {
    static BlastShield s;
    return s;
}

EffectCopies& TheEffectCopies() {
    static EffectCopies copies;
    return copies;
}

}  // namespace CoopRogueMake
