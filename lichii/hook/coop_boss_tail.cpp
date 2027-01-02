// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_boss_tail.h"

#include <algorithm>
#include <chrono>

namespace CoopBossTail {

void Tail::Reset() {
    state_ = State::game;
    in_state_ms_ = 0;
    up_ms_ = kNumbers.up_ms;
    open_from_ = 0;
    attack_ = false;
}

void Tail::Forget() {
    std::lock_guard lock(mutex_);
    Reset();
    look_ = {};
    seen_ms_ = 0;
}

void Tail::Open(std::int32_t life) {
    state_ = State::open;
    in_state_ms_ = 0;
    open_from_ = life;
    attack_ = false;
}

std::string Tail::Close(std::string_view why) {
    state_ = State::closed;
    in_state_ms_ = 0;
    attack_ = true;
    attack_ms_ = 0;
    asks_ = up_asks_ = 0;
    asked_ms_ = 0;
    return "closed (" + std::string(why) + "): life " + std::to_string(open_from_) + " -> " +
           std::to_string(look_.life) + " in this opening; hits on it take nothing and blades bounce off";
}

std::string Tail::See(const Look& look, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    const bool same = look.actor == look_.actor;
    const std::uint64_t step = same && seen_ms_ != 0 ? std::min(now_ms - seen_ms_, kMaxStepMs) : 0;
    const std::int32_t lost = same ? look_.life - look.life : 0;
    look_ = look;
    seen_ms_ = now_ms;
    if (!same) Reset();
    if (!look.on || look.actor == 0 || look.life <= 0) {
        const bool was = state_ != State::game;
        Reset();
        return was ? "the game's own again (he is beaten, nobody else is up near him, or the option is off)" : "";
    }
    const bool new_down = look.down && up_ms_ >= kNumbers.up_ms;
    up_ms_ = look.down ? 0 : up_ms_ + step;
    in_state_ms_ += step;
    std::string line;
    if (state_ == State::game) {
        state_ = State::closed;
        in_state_ms_ = 0;
        line = "closed: hits on it take nothing and blades bounce off, until his light-arrow down";
    }
    if (state_ == State::open) {
        if (open_from_ - look.life >= look.open_life) return Close("its share of his life is taken");
        if (in_state_ms_ >= kNumbers.open_ms) return Close("its time is over");
        return line;
    }
    if (new_down || in_state_ms_ >= kNumbers.unopened_ms) {
        Open(look.life);
        return std::string(new_down ? "open: he is down" : "open by itself: nobody opened it for a long time") +
               ", life " + std::to_string(look.life);
    }
    // A copy: only the owner's word takes his life while ours is closed, so his tail is open there. A game that came in
    // later counts the long wait from another moment than the owner; it is open here from now on too.
    if (!look.ours && lost > 0 && in_state_ms_ >= kNumbers.late_ms) {
        Open(look.life + lost);
        return "open: he loses life in his owner's game, life " + std::to_string(look.life);
    }
    if (attack_) {
        attack_ms_ += step;
        if (look.attacking) {
            attack_ = false;
            return "his attack after the opening is seen (asked " + std::to_string(asks_) + " times here)";
        }
        if (attack_ms_ >= kNumbers.attack_wait_ms ||
            (asks_ >= kNumbers.attack_asks && now_ms - asked_ms_ >= kNumbers.attack_again_ms)) {
            attack_ = false;
            return "no attack of his seen after the opening (asked " + std::to_string(asks_) + " times here): left to him";
        }
    }
    return line;
}

State Tail::Now(std::uint64_t now_ms) const {
    std::lock_guard lock(mutex_);
    return Fresh(now_ms) ? state_ : State::game;
}

Tail::Bodies Tail::Seen(std::uint64_t now_ms) const {
    std::lock_guard lock(mutex_);
    return Fresh(now_ms) ? Bodies{look_.actor, look_.attention, look_.ours} : Bodies{};
}

bool Tail::AttackDue(std::uint64_t now_ms) const {
    std::lock_guard lock(mutex_);
    if (!attack_ || !Fresh(now_ms) || !look_.ours || look_.attacking ||
        (asks_ + up_asks_ != 0 && now_ms - asked_ms_ < kNumbers.attack_again_ms)) {
        return false;
    }
    return look_.down ? up_asks_ < kNumbers.up_asks : !look_.hurt && asks_ < kNumbers.attack_asks;
}

void Tail::AttackAsked(std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    ++(look_.down ? up_asks_ : asks_);
    asked_ms_ = now_ms;
}

Tail& TheTail() {
    static Tail tail;
    return tail;
}

State TailNow() {
    return TheTail().Now(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                        std::chrono::steady_clock::now().time_since_epoch())
                                                        .count()));
}

}  // namespace CoopBossTail
