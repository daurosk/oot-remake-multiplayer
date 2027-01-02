// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_ganon_arrows.h"

#include <utility>

namespace CoopGanonArrows {

void Arrows::Clear() {
    who_ = 0;
    told_ = 0;
    let_ = false;
    go_ = false;
}

bool Arrows::Protected(std::uint64_t now_ms) const {
    return look_.helpers != 0 || (helpers_met_ && now_ms - helpers_ms_ < kNumbers.clear_ms);
}

bool Arrows::Walk(const Look& look, std::uint64_t now_ms) {
    const bool anew = look.body != look_.body;
    const bool taken = look.ours && (anew || !look_.ours);
    look_ = look;
    if (!look.on || anew) {
        Clear();
        line_.reset();
        helpers_met_ = false;
    }
    if (!look.on) {
        return false;
    }
    if (look.helpers != 0) {
        helpers_ms_ = now_ms;
        helpers_met_ = true;
    }
    if (look.down) {
        // (A tail opened by its own clock keeps the count: only a down uses it up. The caller says which.)
        if (let_ || Hits() >= Needed()) Clear();
        return false;
    }
    if (let_ && now_ms - let_ms_ >= kLetMs) {
        let_ = false;
    }
    // Another game's count: always while it runs him, and added to ours once when he comes to us.
    if (const auto theirs = look.theirs ? Unpack(*look.theirs) : std::nullopt) {
        if (!look.ours) who_ = *theirs;
        if (taken) who_ |= *theirs;
    }
    const unsigned hits = Hits();
    if (hits > told_ && hits < Needed()) {
        line_ = "Light Arrow " + std::to_string(hits) + " of " + std::to_string(Needed());
    }
    told_ = hits;  // (fewer: he was down, the next one is told again)
    if (look.ours && !let_ && hits != 0 && hits >= Needed() && !Protected(now_ms)) {
        let_ = true;
        let_ms_ = now_ms;
        go_ = true;
        return true;
    }
    return false;
}

Arrows::Answer Arrows::Hit(std::uint8_t player, std::uint64_t now_ms) {
    if (!Held() || !look_.ours || player < 1 || player > 16) {
        return Answer::game;
    }
    if (Protected(now_ms)) {
        return Answer::refused;
    }
    const auto bit = static_cast<std::uint16_t>(1u << (player - 1));
    if ((who_ & bit) != 0) {
        return Answer::again;
    }
    who_ |= bit;
    if (Hits() >= Needed()) {
        let_ = true;
        let_ms_ = now_ms;
        go_ = true;
        return Answer::down;
    }
    return Answer::counted;
}

void Arrows::Refused(std::uint64_t now_ms) {
    if (said_ && now_ms - said_ms_ < kNumbers.say_ms) {
        return;
    }
    said_ = true;
    said_ms_ = now_ms;
    line_ = "Ganon is protected: beat his helpers";
}

void Arrows::Again(std::uint64_t now_ms) {
    if (again_ && now_ms - again_ms_ < kNumbers.say_ms) {
        return;
    }
    again_ = true;
    again_ms_ = now_ms;
    line_ = "Light Arrow " + std::to_string(Hits()) + " of " + std::to_string(Needed()) + ": another player must hit him";
}

std::optional<std::string> Arrows::Line() { return std::exchange(line_, std::nullopt); }

Shared& TheFight() {
    static Shared f;
    return f;
}

}  // namespace CoopGanonArrows
