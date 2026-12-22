// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-rally-0151 P-C: the rally ball goes to every player (PC-1, R2), on the owner's side.
//
// While a rally ball (CoopEnemyShots::IsRallyBall) of our boss flies, its target slot 0 is locked: Steer
// (coop_boss_game.cpp) does not steer it, so the boss's parry sends the ball back to the player it was aimed at. When a
// player returns it (the owner's applied return, CoopBossShooter::Table::ApplyReturn, or our own Link's), the next
// pick is random: any player in the boss's area who is not down, the one who returned it too (NextPick). A volley's
// first ball goes at a random one as well (FirstPick). Steer puts the next pick in slot 0 before the owner's reflect
// call is made (R2: the table's reflect waits for Picked, at most kPickWaitMs), so the boss's parry of the same ball
// goes to the next player inside one ball's life.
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

namespace CoopBossRally {

inline constexpr std::uint64_t kLockKeepMs = 1500;   // no ball of the boss seen this long: the lock ends
inline constexpr std::uint64_t kSteeredKeepMs = 2000;  // Steer has not seen the boss this long: not ours

// The next pick after `returner` sent the ball back: any fit player (Steer's candidates: within CoopBossAim::kAreaM of
// the boss, not downed or away) with the same chance, `returner` too. Nobody fits: `returner`. `random`: a random number.
std::uint8_t NextPick(std::span<const std::uint8_t> fit, std::uint8_t returner, std::uint32_t random);

// The bosses with a ball rally (the makers of the IsRallyBall balls).
bool HasRally(std::string_view boss);

// Whom a boss with a rally goes at between its balls, so a volley's first ball goes at a random player too. The pick is
// kept (the ball flies at whoever slot 0 holds when it is shot) and made anew when a ball of it has ended, when an
// attack of it has ended, and when the picked player is not fit any more. Calc thread only.
class FirstPick {
public:
    // A ball of `boss` flies: the next Of picks anew.
    void Ball(std::uint64_t boss);
    // attacking: its own attack sequence runs (none: not read). None: nobody fits.
    std::optional<std::uint8_t> Of(std::uint64_t boss, std::span<const std::uint8_t> fit, std::optional<bool> attacking,
                                   std::uint32_t random);
    void Keep(std::span<const std::uint64_t> bosses);  // bosses not listed are forgotten
    void Forget() { state_.clear(); }

private:
    struct State {
        std::optional<std::uint8_t> player;
        bool attacked = false;
    };
    std::map<std::uint64_t, State> state_;
};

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
