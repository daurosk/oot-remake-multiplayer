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

// The final volley: at this part of his full life or less, a volley goes to every player before he is done with it
// (Rally::StillToReturn). The next down state may finish him there. His down damage is not known, so it is a part of his
// life.
inline constexpr std::int64_t kFinalLifePart = 4;  // a quarter
// The final volley waits this long at most for the next player to send one back, counted from the last one who did. A
// player who stands idle or far off, or never hits a ball, then holds him up no longer: the next return reaches him.
inline constexpr std::uint64_t kWaitForOthersMs = 45'000;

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

    // A held return by `player` was not ended (the game refused its sleep: Table::TakeUnheld): it does not count.
    void NotHeld(std::string_view boss, std::uint8_t player);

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
    // The object walk: a boss's life as our game reads it. Above 1/kFinalLifePart of it no volley is final, and the
    // returns counted so far are dropped.
    void Life(std::string_view boss, std::int32_t life, std::int32_t max);
    // Steer: `boss` is in its down state: the next volley counts anew.
    void Down(std::string_view boss);
    // Steer, each frame: the fit players now. Who went down, left or is gone is not in it, so is not waited for.
    void Fit(std::string_view boss, std::vector<std::uint8_t> fit);
    // A return by `from` must not reach the boss (it is counted and its ball ended): the final volley, and another fit
    // player has not returned one yet (waited for kWaitForOthersMs at most). `boss`: its name or a maker, as Returned. Ask
    // before Returned.
    bool Hold(std::string_view boss, std::uint8_t from, std::uint64_t now_ms) const;
    // Whom the next ball may go at. Final volley: the fit players who have not returned one since he was last down, our
    // own Link (0) only when no other is left: its game sends the ball back at once, so its return is best the last one.
    // All of them have, no final volley, or the wait is over (kWaitForOthersMs): every fit player. So it
    // is empty only when `fit` is.
    std::vector<std::uint8_t> StillToReturn(std::string_view boss, std::span<const std::uint8_t> fit,
                                            std::uint64_t now_ms) const;
    // Who returned one in the final volley, as component 44 says it (bit n - 1: player n; `self` is our number).
    // nullopt: nobody.
    std::optional<std::uint16_t> DoneMask(std::string_view boss, std::uint8_t self) const;
    // The same from another game that owns `boss`: ours to go on with when he is handed to us.
    void Handed(std::string_view boss, std::uint16_t mask, std::uint8_t self, std::uint64_t now_ms);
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
        bool final_volley = false;
        std::vector<std::uint8_t> fit;   // Steer's fit players, all of them
        std::vector<std::uint8_t> done;  // who returned a ball in the final volley, once for each ball
        std::uint64_t counted_ms = 0;    // when `done` last got a new player
    };
    static bool Locked(const State& s, std::uint64_t now_ms);
    static bool Done(const State& s, std::uint8_t player);
    static bool Waits(const State& s, std::uint64_t now_ms);  // the final volley, and its wait is not over
    mutable std::mutex mutex_;
    std::map<std::string, State, std::less<>> bosses_;
    std::vector<std::string> picked_;
};

Rally& TheRally();

}  // namespace CoopBossRally

#endif
