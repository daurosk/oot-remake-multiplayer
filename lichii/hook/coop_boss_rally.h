// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-rally-0151 P-C: the rally ball goes to every player (PC-1, R2), on the owner's side.
//
// While a rally ball (CoopEnemyShots::IsRallyBall) of our boss flies, its target slot 0 is locked: Steer
// (coop_boss_game.cpp) does not steer it, so the boss's parry sends the ball back to the player it was aimed at. When a
// player returns it (the owner's applied return, CoopBossShooter::Table::ApplyReturn, or our own Link's), the next
// pick is random: any player in the boss's area who is not down, the one who returned it too (NextPick). A volley's
// first ball goes at a random one as well (FirstPick). Steer puts the next pick in slot 0 once the ball flies back to him,
// never while it still flies at a player (fix-ganondorf-ball-far-0153): his parry (action.parry.module, both bosses) runs
// for the ball's whole way out and back, and the game cancels it when, more than 10 frames into the way out, his slot 0
// target stands more than ParryCancelAngle (15 degrees, seen from him) off the ball. The ball sent back then hits him as
// a stun. Players close together stay inside that angle; players apart did not.
// Player numbers are local ones: 0 is our own Link, another player their number (CoopBossAim::Board).
#ifndef COOP_BOSS_RALLY_H
#define COOP_BOSS_RALLY_H

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopBossRally {

// fix-phantom-return-stall-0152: whether our Link sent a rally ball back, from the ball's own Shootable state
// (0 Sleep, 1 Prepare, 2 Shoot, 3 Stationary, 4 Reflected, 5 UsedExternally; `state_read` false: not read) and
// `sword_hit`, our Link's reflect-kind hit in the ball's hit list. Reflected is the game's own word for it. The hit
// list alone counts only while the ball still flies (Shoot: the game turns it Reflected within the frame) or when the
// state was not read. A ball that hit our Link first is asleep, and a swing that touches it in the same frames is no
// return: the game alone hurts Link and nothing flies back (g5ae-pg B 62489-62497: 'our Link took hit ... 4 quarters',
// 'state 0', then 'sent back by our Link ... said to the owner', and the owner asked a fall for a ball nobody returned).
inline bool ReturnCounts(bool state_read, std::int32_t state, bool sword_hit) {
    if (state_read && state == 4) {
        return true;
    }
    return sword_hit && (!state_read || state == 2);
}

inline constexpr std::uint64_t kLockKeepMs = 1500;   // no ball of the boss seen this long: the lock ends
inline constexpr std::uint64_t kBallGoneMs = 300;    // a returned ball not seen this long is over: the next pick may go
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

// fix-phantom-ganon-rally-0152: the final volley is off (LICHII_COOP_BOSS_FINAL_VOLLEY=1: on): it ended balls that were
// sent back and could keep him up for 45 s, and a stun said by another player's game does not go through it.
bool FinalVolleyOn();
inline constexpr std::uint64_t kBallHitMs = 500;  // a ball seen this lately may be what hit (Rally::BallHit)
inline constexpr float kBallHitM = 8.0f;          // nearer to him than this: his body or spear may have hit

// fix-phantom-ganon-rally-0152: the balls our own Link sent back in our game. In a copy's game such a ball reaches the
// boss copy and hits it, but the game names the ball or its maker as the attacker, so the hit was read as nobody's and
// no stun was said to his owner: only the owner could ever put him down. The object walk alone.
class OurReturns {
public:
    static constexpr std::uint64_t kKeepMs = 1000;  // the ball bursts at him: its hit may be read a little later
    // Each walk, each ball that flies back to him. `by_owner`: another player sent it back (the owner's reflect, made
    // here): not ours, unless ours already was (the owner's reflect is then the answer to our own return).
    // fix-shield-nut-r3-0152: and it stays theirs while it flies back, whatever by_owner says later. The shooter table
    // forgets who sent it when the enemy changes owner: the old owner then took the returner's nut for its own Link's,
    // and said the same hit a second time.
    void Note(std::uint64_t ball, bool by_owner, std::uint64_t now_ms);
    // Did a ball of ours hit `boss`? `attacker`: whom the hit names (0: gone or not read).
    bool Hit(std::uint64_t boss, std::uint64_t attacker, std::uint64_t now_ms) const;
    // Is `ball` one our Link sent back (after its Note of this walk)?
    bool Ours(std::uint64_t ball) const;

private:
    // Not seen flying back this long: over. (Noted every walk; an address may be a new ball's, or a parried one's.)
    static constexpr std::uint64_t kTheirsGapMs = 300;
    std::map<std::uint64_t, std::uint64_t> balls_;   // ball: last seen flying back
    std::map<std::uint64_t, std::uint64_t> theirs_;  // the same, one another player sent back
};

// The bosses with a ball rally (the makers of the IsRallyBall balls).
inline bool HasRally(std::string_view boss) {
    return boss == "Enemy_DungeonBoss_PhantomGanon" || boss == "Enemy_DungeonBoss_Ganondorf";
}

// fix-rally-ball-dies-on-copy-0152: a rally ball in our game must not end on another player's body here: whether it hits
// them is judged in their own game, and their return comes a trip later. The owner's ball burst on the returner's copy
// about when the return arrived, so nothing was left to fly back. So those bodies take no contact while a ball flies
// (CoopBossGuard's no-hit request). Presentation thread only.
class BallPass {
public:
    static constexpr std::uint64_t kKeepMs = 300;    // no ball near a body this long: let go
    static constexpr std::uint64_t kListMs = 1'500;  // and this long: the let-go bodies are not listed any more
    // fix-phantom-ball-wrong-player-0152: a body is held only while a ball that was SHOT (not one he still charges, not
    // one sent back to him) is this near to it. Held from the charge on, as before, the game took the held player out of
    // his target slot 0 at once and put its own Link there (pg-f424b game-out-A 23054-23094: slot0=copy P2 until the
    // guard's line, slot0=ours 28 frames later), so every ball for another player flew at the boss owner's Link.
    static constexpr float kNearM = 6.0f;
    // fix-ganondorf-ball-far-0153: `spare`: the ball is for this player and waits before their figure (BallWait::Spares),
    // so it does not touch the body. Not held: held, the game takes them out of slot 0 while the ball flies at them, and
    // his parry is cancelled (the angle above).
    struct Body {
        std::uint64_t actor = 0;
        std::optional<std::array<float, 3>> at;  // its place (none: not read, held as if near)
        bool spare = false;
    };
    // The walk: where the shot balls are now (empty: none, nothing changes).
    void Balls(std::span<const std::array<float, 3>> shot, std::uint64_t now_ms);
    // The other players' bodies as they are shown now -> each body to hold (true) or let go (false). A held body not
    // shown any more is still listed, to be let go. `known`: the last walk saw that actor (never one that is gone).
    std::vector<std::pair<std::uint64_t, bool>> Bodies(std::span<const Body> shown,
                                                       const std::function<bool(std::uint64_t)>& known,
                                                       std::uint64_t now_ms);
    void Forget();

private:
    std::uint64_t ball_ms_ = 0;  // shot balls last seen (0: never)
    std::vector<std::array<float, 3>> shot_;
    std::map<std::uint64_t, std::uint64_t> near_ms_;  // body: a shot ball last near it (listed for kListMs after)
};
// A body is held by BallPass now (any thread): Steer does not put a held player back in slot 0, the game would take
// them out again.
bool PassHolds();

// fix-rally-ball-waits-for-player-0152: whether that player hits a ball is known in their own game alone, and their word
// (sent back: rally_return; over: rally_over) comes a round trip after our ball is at their figure here. Ours flew
// through the figure into the floor 20 to 50 ms before the return came (rc4 hand test, owner's log 12050 -> 12054,
// 12450 -> 12452), so nothing was left to send back: no ball on this screen, and his fall was asked whatever the count.
// Now such a ball waits just before the figure, placed there each frame with the game's own setter (which keeps its
// speed: let go, it flies on), until the word comes. Presentation thread only.
class BallWait {
public:
    // It waits this far from the player's body (a line from the feet to kBodyM over them), or from where that body stood
    // as the ball was shot: he shoots at that place, and there the floor ends the ball when the player has moved on. A
    // Link's sword met it about 2 m before its end (rc4 hand test, the other player's log 12086, 12117).
    static constexpr float kReachM = 1.5f;
    static constexpr float kBodyM = 1.5f;
    // From our reading of its place to the game's step with our place in it: three frames at 30 a second. It is put where
    // it will be by then, so it does not jump back.
    static constexpr float kLeadS = 0.1f;
    // fix-ganondorf-ball-far-0153: a figure that walks at the waiting ball pushes it back toward where it was shot, so it
    // is never nearer than this (the ball's radius is 0.5 m).
    static constexpr float kTouchM = 1.3f;
    static constexpr float kBackM = 0.1f;            // in steps of this
    static constexpr std::uint64_t kSpareMs = 500;  // Spares: longer than BallPass::kKeepMs, so a ball that turned holds nobody
    struct Ball {
        std::uint64_t actor = 0;
        std::array<float, 3> at{};
        bool shot = false;                    // its Shootable state is Shoot: it flies at a player
        std::optional<std::uint8_t> player{};  // whom it goes at now, when it is to wait for them (none: our own Link,
                                               // or a player whose return this game need not wait for)
        std::uint64_t shown_ms = 0;  // how late that player's game shows our boss, so shoots the ball there
    };
    // Where a player's figure stands here (none: down, gone or not shown: nothing waits for them).
    using Figure = std::function<std::optional<std::array<float, 3>>(std::uint8_t)>;
    struct Hold {
        std::uint64_t actor = 0;
        std::array<float, 3> at{};
    };
    // Each frame, every rally ball -> the ones to keep in place now. There is no fixed time for a lost or late word: a
    // ball waits at most as long as it flew. Their game flies the same leg, begun one trip after ours, and its word takes
    // one trip more, so a word later than that needs a round trip longer than the whole flight. A copy shoots when its
    // throw is shown, so that player's shown delay (Ball::shown_ms) is waited on top (design-boss-copies-0152 P4).
    std::vector<Hold> See(std::span<const Ball> balls, const Figure& figure, std::uint64_t now_ms);
    // That player's game says the ball is over there: it waits no more on this leg.
    void Over(std::uint64_t ball);
    // That player's ball does not touch their figure here (it is on its way and will wait, waits, or was just sent back).
    bool Spares(std::uint8_t player, std::uint64_t now_ms) const;
    void Forget() {
        legs_.clear();
        spared_.clear();
    }
    std::vector<std::string> TakeNotes() { return std::exchange(notes_, {}); }

private:
    struct Leg {
        std::uint64_t shot_ms = 0;
        std::array<float, 3> from{};
        std::optional<std::uint8_t> player{};  // this leg's, whoever is picked next
        std::optional<std::array<float, 3>> aim{};
        std::uint64_t held_ms = 0;  // 0: not yet
        std::uint64_t shown_ms = 0;  // (Ball)
        std::array<float, 3> place{};
        bool over = false;  // their word came
        bool done = false;  // let go: not held again on this leg
    };
    std::map<std::uint64_t, Leg> legs_;
    std::map<std::uint8_t, std::uint64_t> spared_;  // player: when Spares was last true of them
    std::vector<std::string> notes_;
};

// fix-rally-ball-dies-on-copy-0152: what our boss's ball did after another player's applied return. It flies on to him
// (the game's own parry or fall), or it is gone (it ended before the return came: the floor, a wall, lag): then that
// return must still count, so his own knock-down move is asked when the ball would have reached him. Only an applied
// return starts one, never an arrow or a sword. Presentation thread only.
class ReturnWatch {
public:
    static constexpr float kReachM = 7.0f;  // this near to him: the game's own parry or fall from here (watched)
    // From the applied return to him. The return is applied a round trip and the next pick's wait after the swing, and
    // the returner's own ball is then well on its way (10 to 15 m at 7 to 19 m/s).
    static constexpr std::uint64_t kFlightMs = 700;
    // It flies on and came no nearer to him for this long: counted as lost. fix-phantom-ball-wrong-player-0152: counted
    // from when it was last seen nearer (kNearerM), not from the return: a ball still on its way to him is never lost,
    // however slowly the game runs (pg-f424b game-out-B 52698: 'never came near him' 4975 ms after the return with
    // the ball 2 m nearer and still flying, the games stepped at about 1/20 speed).
    static constexpr std::uint64_t kGiveUpMs = 4000;
    static constexpr float kNearerM = 0.5f;
    struct Ball {
        std::uint64_t actor = 0;
        std::array<float, 3> at{};
    };
    struct Lost {
        std::uint64_t boss = 0;
        std::uint8_t from = 0;
        // fix/boss-rally-fable-0152: not lost: the ball reached him. His own parry or fall is watched for
        // (Sync::BallReached), so a ball that flies through him counts too.
        bool reached = false;
    };
    // `ball`: the actor of the returned record (0: none, gone already).
    void Applied(std::uint64_t boss, std::uint8_t from, std::uint64_t ball, std::uint64_t now_ms);
    // Each walk: the rally balls alive, and where a boss is (nullopt: gone). The returns whose fall is due now.
    std::vector<Lost> See(std::span<const Ball> balls,
                          const std::function<std::optional<std::array<float, 3>>(std::uint64_t)>& place,
                          std::uint64_t now_ms);
    std::vector<std::string> TakeNotes() { return std::exchange(notes_, {}); }
    void Forget() { open_.clear(); }

private:
    struct Open {
        std::uint64_t boss = 0;
        std::uint8_t from = 0;
        std::uint64_t ball = 0;
        std::uint64_t at_ms = 0;
        float first = -1.0f;  // its distance to him when first seen after the return (< 0: not seen)
        float last = -1.0f;
        float nearest = -1.0f;        // the nearest it was seen to him (< 0: not seen)
        std::uint64_t nearer_ms = 0;  // when it last came nearer (0: never since it was first seen)
        bool lost = false;
    };
    std::vector<Open> open_;
    std::vector<std::string> notes_;
};

// fix-ganondorf-ball-far-0153, log only: a rally ball that stays (orbs were left on both screens after Ganondorf's charge
// attack; no log shows which game missed their end). Said once for each ball and state, in every game. Presentation
// thread only.
class BallAge {
public:
    // His charge attack's loop holds them 180 frames (6 s); a reflected one ends itself after 240 (8 s).
    static constexpr std::uint64_t kOldMs = 10'000;
    struct Ball {
        std::uint64_t actor = 0;
        std::array<float, 3> at{};
        std::int32_t state = -1;  // its Shootable state (0: asleep, not looked at)
    };
    struct Old {
        std::uint64_t actor = 0;
        std::int32_t state = -1;
        std::uint64_t ms = 0;  // in that state
        float moved = 0.0f;    // from where that state began, metres
    };
    // Each walk, every rally ball (none too).
    std::vector<Old> See(std::span<const Ball> balls, std::uint64_t now_ms);

private:
    struct Since {
        std::int32_t state = -1;
        std::uint64_t at_ms = 0;
        std::array<float, 3> from{};
        bool said = false;
    };
    std::map<std::uint64_t, Since> balls_;
};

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

    // The object walk, after Balls: a ball of `maker` flies `back` to him, or none does and one flies at a player. The next
    // pick is Steer's to make only once it flies back (Frame::returner). Shot again before Steer picked: it flies at the
    // same player as before, so no pick is made for that return.
    void Flight(std::string_view maker, bool back, std::uint64_t now_ms);

    // A held return by `player` was not ended (the game refused its sleep: Table::TakeUnheld): it does not count.
    void NotHeld(std::string_view boss, std::uint8_t player);

    struct Frame {
        bool locked = false;                    // a ball of the boss flies: slot 0 is not steered
        bool fresh = false;                     // the first locked frame of this ball
        std::optional<std::uint8_t> target;     // whom the ball goes at
        std::optional<std::uint8_t> returner;   // a return waiting for its next pick, its ball flying back (or gone)
        std::uint64_t leg_ms = 0;               // when the ball's present leg began
    };
    // Steer, each frame, for each steered boss of ours.
    Frame See(std::string_view boss, std::uint64_t now_ms);
    // Steer: whom the boss goes at (unlocked: its pick; locked: the next pick it set, which ends the waiting return).
    void Aimed(std::string_view boss, std::uint8_t player, std::uint64_t now_ms);
    // The object walk: a boss's life as our game reads it. Above 1/kFinalLifePart of it no volley is final, and the
    // returns counted so far are dropped.
    void Life(std::string_view boss, std::int32_t life, std::int32_t max);
    // Steer: `boss` is in its down state: the next volley counts anew.
    void Down(std::string_view boss);
    // Steer, each frame: the fit players now (`fit`: a ball can go at them), and who is waited for in the final volley
    // (`waited`, WaitedFor; none given: the fit ones). Who went down is in neither; who left is
    // out of `waited` within 5 s (their last place is old then).
    void Fit(std::string_view boss, std::vector<std::uint8_t> fit,
             std::optional<std::vector<std::uint8_t>> waited = std::nullopt);
    // `player` (not 0) is fit now: up, in his area, their copy here (Fit).
    bool StillFit(std::string_view boss, std::uint8_t player) const;
    // A return by `from` must not reach the boss (it is counted and its ball ended): the final volley, and another player
    // who is waited for has not returned one yet (for kWaitForOthersMs at most). `boss`: its name or a maker, as Returned. Ask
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
    // A hit of our boss on a player `metres` from him is his rally ball's (one flew just now, too far for a blow).
    bool BallHit(std::string_view boss, float metres, std::uint64_t now_ms) const;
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
        bool back = false;              // a ball of it flew back at him when last seen (Flight)
        std::uint64_t leg_ms = 0;
        bool final_volley = false;
        std::vector<std::uint8_t> fit;   // Steer's fit players, all of them
        std::vector<std::uint8_t> waited;  // who the final volley waits for: they, and who no ball can go at just now
        std::vector<std::uint8_t> done;  // who returned a ball in the final volley, once for each ball
        std::uint64_t counted_ms = 0;    // when `done` last got a new player
    };
    static bool Locked(const State& s, std::uint64_t now_ms);
    static bool Done(const State& s, std::uint8_t player);
    static bool Waits(const State& s, std::uint64_t now_ms);  // the final volley, and its wait is not over
    mutable std::mutex mutex_;
    std::map<std::string, State, std::less<>> bosses_;
};

Rally& TheRally();

// Who the final volley waits for: the players a ball can go at (`fit`, 0: our own Link), and every player who is up in his
// area by the place they send (`up`, CoopBossDown::PlayersUpNear: bit n - 1, player n; `self` is our number). A player
// close beside our own Link has no body to aim at here, and plays all the same.
std::vector<std::uint8_t> WaitedFor(std::span<const std::uint8_t> fit, std::uint16_t up, std::uint8_t self);

// Steer, while a ball flies: slot 0 may be put back to the ball's player (the game took them out while their body let the
// ball pass). Not while a body is held (`holds`: PassHolds), and only a player who still fits (`fit`: up, here, their copy
// not about to be deleted).
bool PutsBack(const Rally::Frame& rally, std::span<const std::uint8_t> fit, bool holds);

}  // namespace CoopBossRally

#endif
