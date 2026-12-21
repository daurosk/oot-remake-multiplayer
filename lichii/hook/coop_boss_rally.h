// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-rally-0151 P-C: the rally ball goes to every player (PC-1, R2), on the owner's side.
//
// While a rally ball (CoopEnemyShots::IsRallyBall) of our boss flies, its target slot 0 is locked: Steer
// (coop_boss_game.cpp) does not steer it, so the boss's parry sends the ball back to the player it was aimed at. When a
// player returns it (the owner's applied return, CoopBossShooter::Table::ApplyReturn, or our own Link's), the next
// pick is the nearest OTHER fit player within kPickM of the boss, else the one who returned it (PC-1). Steer puts that
// pick in slot 0 before the owner's reflect call is made (R2: the table's reflect waits for Picked, at most
// kPickWaitMs), so the boss's parry of the same ball goes to the next player inside one ball's life.
// Player numbers are local ones: 0 is our own Link, another player their number (CoopBossAim::Board).
#ifndef COOP_BOSS_RALLY_H
#define COOP_BOSS_RALLY_H

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "coop/protocol/messages.hpp"

namespace CoopBossRally {

inline constexpr float kPickM = 20.0f;               // PC-1: the next pick is within this of the boss
inline constexpr float kFarM = 40.0f;                // a player farther than this from the boss is not fit
inline constexpr std::uint64_t kLockKeepMs = 1500;   // no ball of the boss seen this long: the lock ends
inline constexpr std::uint64_t kSteeredKeepMs = 2000;  // Steer has not seen the boss this long: not ours

// A fit player (Steer's candidates: in the boss room, not downed or away) and where they are.
struct Fit {
    std::uint8_t player = 0;
    coop::protocol::Vec3 at{};
};

// PC-1: the next pick after `returner` sent the ball back: the nearest other fit player within kPickM of the boss,
// else `returner` (solo: our Link). Fit players farther than kFarM from the boss do not count.
std::uint8_t NextPick(const coop::protocol::Vec3& boss, std::span<const Fit> fit, std::uint8_t returner);

class Rally {
public:
    // The object walk: the makers (CoopEnemyShots::MakersOf, a boss name or its start) of the rally balls alive in our
    // game now (RallyMakers).
    void Balls(std::span<const std::string_view> makers, std::uint64_t now_ms);
    // A return of our boss's ball: the owner's applied one (ApplyReturn) or our own Link's (player 0). Only for a
    // boss Steer steers (ours); the next pick is Steer's to make. `boss`: its name or a maker (its name's start).
    // False: no boss of ours by that name is steered now (no next pick will come).
    bool Returned(std::string_view boss, std::uint8_t player, std::uint64_t now_ms);

    struct Frame {
        bool locked = false;                    // a ball of the boss flies: slot 0 is not steered
        bool fresh = false;                     // the first locked frame of this ball
        std::optional<std::uint8_t> target;     // whom the ball goes at
        std::optional<std::uint8_t> returner;   // a return waiting for its next pick
        std::uint64_t leg_ms = 0;               // when the ball's present leg began
    };
    // Steer, each frame, for each steered boss of ours.
    Frame See(std::string_view boss, std::uint64_t now_ms);
    // Steer: whom the boss goes at (unlocked: its pick; locked: the next pick it set, which ends the waiting return).
    void Aimed(std::string_view boss, std::uint8_t player, std::uint64_t now_ms);
    // The object walk: bosses whose next pick was set since the last ask (their owner's reflect may go now, R2).
    std::vector<std::string> TakePicked();
    // Whom the ball of `boss` goes at now (ApplyReturn's target), none when not locked.
    std::optional<std::uint8_t> Target(std::string_view boss, std::uint64_t now_ms) const;
    void Forget();

private:
    struct State {
        std::uint64_t ball_ms = 0;      // a ball of it seen (0: never)
        std::uint64_t steered_ms = 0;   // Steer saw it
        bool flying = false;            // locked as of the last See
        std::optional<std::uint8_t> target;
        std::optional<std::uint8_t> returner;
        std::uint64_t leg_ms = 0;
    };
    static bool Locked(const State& s, std::uint64_t now_ms);
    mutable std::mutex mutex_;
    std::map<std::string, State, std::less<>> bosses_;
    std::vector<std::string> picked_;
};

Rally& TheRally();

}  // namespace CoopBossRally

#endif
