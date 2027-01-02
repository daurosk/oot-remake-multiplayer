// SPDX-License-Identifier: GPL-3.0-or-later
// ganon-tail: Ganon's tail (the first half of his fight) is closed until the front opens it. Closed: nothing hurts it
// and a blade bounces off as off a rock. His light-arrow down opens it for a short time or a share of his life,
// whichever is first; then it closes and he attacks. Only with Multiplayer fights on and another player up near him;
// else the tail is the game's own (it takes every hit at any time). His second half is not touched: there the game
// itself keeps the tail shut until the end.
//
// Every game works it out from what it sees of him (his animation and life); what a hit takes is the owner's answer,
// as his life is the owner's. Pure: tests/lichii/boss_tail_test.cpp. The game's side: coop_boss_tail_game.cpp (lock-on
// point, his attack) and the Life step (hits, bounce).
#ifndef COOP_BOSS_TAIL_H
#define COOP_BOSS_TAIL_H

#include "coop_pvp_native.h"

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include "coop_ganon_raid.h"

namespace CoopBossTail {

inline constexpr std::string_view kBoss = "Enemy_DungeonBoss_Ganon";
inline constexpr std::string_view kAttention = "Enemy_DungeonBoss_Ganon_Attention";  // the lock-on point on his tail

// Every number of the rule.
struct Numbers {
    std::uint64_t open_ms = CoopGanonRaid::kOpenMs;  // an opening lasts this long, for every group
    std::uint64_t unopened_ms = 60'000;  // closed this long: it opens by itself once (no arrows is no dead end)
    std::uint64_t late_ms = 3'000;       // closed this long: life he loses in a copy is a hit in an opening we do not know of
    std::uint64_t up_ms = 1'000;         // up this long before another down is a new one
    std::uint64_t attack_wait_ms = 10'000;  // his attack after an opening waits this long for him to be up
    std::uint64_t attack_again_ms = 500;    // asked but not seen: asked again after this
    int attack_asks = 3;                    // this many times
    int up_asks = 3;                        // he still lies as it closes: the same attack gets him up, asked this often
};
inline constexpr Numbers kNumbers{};

// The walk reads him several times a second. A longer gap (a load, a hitch, a pause) counts as this much, so an opening is not
// lost in it; after kFreshMs with no reading the tail is the game's own.
inline constexpr std::uint64_t kMaxStepMs = 250;
inline constexpr std::uint64_t kFreshMs = 1'500;

// A hit's body-part word (CoopHitReplay::kRecPart, low half): his tail's bit (his hands are bits 0 and 1, his head 5).
inline constexpr std::uint32_t kTailPart = 1u << 4;
// The Life step's own copy of the guard type (it turns the knock-back with it): 0 while we hold the guard type.
inline constexpr std::uint64_t kLifeGuardTaken = 0x1cbc;

enum class State : std::uint8_t {
    game,  // the game's own tail: no fight with him, alone, the option off, his second half
    closed,
    open,
};

class Tail {
public:
    struct Look {
        std::uint64_t actor = 0;
        std::uint64_t attention = 0;  // the lock-on point's actor (0: not seen)
        std::int32_t life = 0;
        bool down = false;       // he plays a down animation
        bool hurt = false;       // a hit reaction or a chance time: not free to attack
        bool attacking = false;  // he plays an attack
        bool ours = false;       // our game owns him
        bool on = false;         // Multiplayer fights, and another player is up near him
        std::int32_t open_life = 10;  // an opening ends when it took this much life (of 36; coop_ganon_raid.h)
    };
    // The object walk, each time. The line to log when something changed, else empty.
    std::string See(const Look& look, std::uint64_t now_ms);
    void Forget();

    State Now(std::uint64_t now_ms) const;
    // The boss and the tail's lock-on point as last seen (0: none, or not seen for kFreshMs).
    struct Bodies {
        std::uint64_t boss = 0;
        std::uint64_t attention = 0;
        bool ours = false;
    };
    Bodies Seen(std::uint64_t now_ms) const;

    // The owner's game: his attack at the end of an opening is to be asked now.
    bool AttackDue(std::uint64_t now_ms) const;
    void AttackAsked(std::uint64_t now_ms);

private:
    bool Fresh(std::uint64_t now_ms) const { return seen_ms_ != 0 && now_ms - seen_ms_ <= kFreshMs; }
    std::string Close(std::string_view why);
    void Open(std::int32_t life);
    void Reset();

    mutable std::mutex mutex_;
    Look look_{};
    State state_ = State::game;
    std::uint64_t seen_ms_ = 0;
    std::uint64_t in_state_ms_ = 0;
    std::uint64_t up_ms_ = kNumbers.up_ms;
    std::int32_t open_from_ = 0;  // his life when the opening began
    bool attack_ = false;
    std::uint64_t attack_ms_ = 0;  // how long it has waited
    std::uint64_t asked_ms_ = 0;
    int asks_ = 0;
    int up_asks_ = 0;              // asked while he still lay
};

Tail& TheTail();

// Whether Ganon's tail is open, closed or the game's own, now. Any thread.
State TailNow();

// What a hit takes of `hurt`: nothing when the tail is closed and the hit struck it.
constexpr std::int32_t Taken(State state, std::uint32_t parts, std::int32_t hurt) {
    return state == State::closed && hurt > 0 && (parts & kTailPart) != 0 ? 0 : hurt;
}

// The guard word on Ganon's Life, in his own Life step: what to write over `found`, or nothing. A blade reads it in our
// Link's step BEFORE our hook there (main+0x49d9a0, the hook main+0x49dcb0), so it is held on him while closed. His own
// guard move for it is left out by the action wrap (coop_boss_native.cpp).
inline std::optional<CoopPvpNative::GuardWord> TailWord(CoopPvpNative::HeldWord& held, std::uint64_t his_life,
                                                        State state, const CoopPvpNative::GuardWord& found) {
    if (state == State::closed) return held.Hold(his_life, found, CoopPvpNative::kGuardSuccessRepelAttacker);
    if (!held.Held() || held.Life() != his_life) return std::nullopt;
    // Back to the game's own; a word the game wrote itself stays.
    const bool ours = found.type == CoopPvpNative::kGuardSuccessRepelAttacker;
    const auto saved = held.Release(found);
    return ours ? saved : std::nullopt;
}

}  // namespace CoopBossTail

#endif
