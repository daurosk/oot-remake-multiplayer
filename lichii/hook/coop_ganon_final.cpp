// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_ganon_final.h"

namespace CoopGanonFinal {

// The opening is over: its time, or its share of his life (not the last share: that one is his death).
bool Downs::Over(std::uint64_t now_ms) const {
    return now_ms - since_ms_ >= CoopGanonRaid::kOpenMs ||
           (start_ > CoopGanonRaid::kLateShare && look_.life <= start_ - CoopGanonRaid::kLateShare);
}

Said Downs::See(const Look& look, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    if (look.actor != look_.actor || !look.eye_stage) {
        lies_ = lifted_ = others_ = false;
        downs_ = asks_ = 0;
        broken_ms_ = 0;
    }
    if (look.ours != look_.ours) {
        asks_ = 0;  // (made ours: our own asks)
    }
    look_ = look;
    look_.down = look.down || (lies_ && look.reaction);
    seen_ms_ = now_ms;
    if (!look.eye_stage || look.life <= 0) {
        return Said::nothing;
    }
    if (look_.down || lies_ || !look.eye_broken) {
        broken_ms_ = 0;
    } else if (broken_ms_ == 0) {
        broken_ms_ = now_ms;
    }
    if (look_.down) {
        last_ms_ = now_ms;
        others_ = look.on || (lies_ && others_);  // (the partner goes down or leaves: the share holds on, so this too)
        if (!lies_) {
            lies_ = true;
            lifted_ = false;
            since_ms_ = now_ms;
            start_ = look.life;
            asks_ = 0;
            ++downs_;
            return Said::down;
        }
        if (look.ours && others_ && !lifted_ && asks_ >= kNumbers.asks && now_ms - asked_ms_ >= kNumbers.again_ms) {
            lifted_ = true;
            return Said::stays;
        }
        return Said::nothing;
    }
    if (lies_ && now_ms - last_ms_ >= kNumbers.gap_ms) {
        lies_ = lifted_ = false;
        return Said::up;
    }
    return Said::nothing;
}

std::uint64_t Downs::UpDue(std::uint64_t now_ms) const {
    std::lock_guard lock(mutex_);
    const bool due = lies_ && !lifted_ && look_.down && look_.ours && others_ && look_.life > 0 &&
                     now_ms - seen_ms_ <= kNumbers.fresh_ms && Over(now_ms) && asks_ < kNumbers.asks &&
                     (asks_ == 0 || now_ms - asked_ms_ >= kNumbers.again_ms);
    return due ? look_.actor : 0;
}

bool Downs::WholeDue(std::uint64_t now_ms) const {
    std::lock_guard lock(mutex_);
    return look_.eye_stage && look_.fight && look_.ours && look_.life > 0 && broken_ms_ != 0 &&
           now_ms - broken_ms_ >= kNumbers.whole_ms;
}

void Downs::Asked(std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    ++asks_;
    asked_ms_ = now_ms;
}

bool Downs::Lifted() const {
    std::lock_guard lock(mutex_);
    return lifted_;
}

int Downs::Count() const {
    std::lock_guard lock(mutex_);
    return downs_;
}

void Downs::Reset() {
    std::lock_guard lock(mutex_);
    look_ = {};
    lies_ = lifted_ = others_ = false;
    downs_ = asks_ = 0;
    broken_ms_ = 0;
}

Downs& TheDowns() {
    static Downs downs;
    return downs;
}

}  // namespace CoopGanonFinal
