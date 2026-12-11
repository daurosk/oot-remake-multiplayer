// SPDX-License-Identifier: GPL-3.0-or-later
//
// PvP: a Deku Nut's stun of our Link (design-pvp-nut-stun, phase 1). The rules only, no game code
// (coop_pvp_stun_game.{h,cpp} asks the game).
//
// - The thrower's game sees its nut's flash hit our `_Pvp` copy (the game's own collision: the nut's Atk sphere on
//   PlayerAttack/AreaAttack, design fact 1) and sends a PVP_STRIKE with source `shot`, amount 0, naming its nut
//   (CoopPvpNative::IsNutFlash, fact 16). Our game's path B takes it as a STUN (CoopPvpNative::DecidePathB): no life,
//   no record replayed (the game has the light-shock stun OFF for a Player: ConditionParam IsEnableLightShock false,
//   fact 3).
// - The stun is Link's own "held still, no hearts" reaction: the Player's Paralyze action verb (149,
//   Player.scheduler.reactionparalyze, fact 4), asked through the game's own request function (main+0xc08f0) as the
//   downed crawl asks Crawl (coop_dbno_body.h), and held as the crawl is held: the game's own requests on our Link's
//   main slot are skipped meanwhile, except the stun's pass list (StunPasses): the crawl's kPassVerbs (the world:
//   falling, landing, sliding, swimming, diving, the void, an event, the game's death) and every `Interrupt*` verb
//   (CoopEnemyFormsGame::kInterruptVerbs: the body's own reactions, a hit's flinch among them, fact 14).
// - Its time is kStunMs on the steady clock (the owner's choice, 2 s; never counted in frames: the owner's game runs
//   at 52 to 154 fps, fact 15). Then the game's Wait (40) is asked once: Link gets up as from the crawl.
// - It ends early, with no Wait asked, on an `Interrupt*` verb other than Paralyze passing (a struck player flinches
//   and is free again, as a struck stunned enemy wakes: StunEnds), on our Link going down (the crawl takes the slot),
//   on our Link lifted by another player (gate S1: the carry owns him),
//   on a scene change (a new Link), on our enemy form coming on during a Link round; PvP turned off ends it with
//   the Wait (he gets up at once).
// - Phase 2, a formed victim (Mode::form): our Link is hidden and the form follows his stick, so nothing is asked of
//   the game: the form's input door (CoopEnemyFormsGame::OnPad) gives no input while the round is on, and the form
//   flinches once at the start (CoopEnemyFormsGame::AskReaction, the glue). It ends by time with no Wait (Link is
//   hidden), and a damaging strike on the form ends it (Struck: the form's flinch, as a reaction verb ends a Link
//   round). The form going off while time is left (a swap back to Link) turns it into a Link round for the time left
//   (Paralyze asked), so a swap is no way out of the stun.
// - A verb of the Interrupt list that a player's own BUTTON asks (Guard 142: the shield) is skipped, not passed: a
//   stunned player's shield press does not end the stun (review-design-pvp-nut-stun builder point).
// - Phase 4: the boomerang stuns AFTER its hit (after_hit): the hit's own flinch comes first, so one reaction verb
//   passing within kPvpHitWaitMs of the start does not end the round (Paralyze is asked again once the game asks its
//   Walk / Wait); any later one ends it as for the nut.
// - StunMercy (our rule against a stun lock, not a game value): no new stun while one runs and for kStunMs after it
//   ended; such a strike is answered `invincible`.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "coop_dbno_body.h"
#include "coop_enemy_forms_game.h"

namespace CoopPvpStun {

inline constexpr std::uint64_t kStunMs = 2000;  // the owner's choice (design 7 Q1, 2026-12-04 01:49 UTC)
// The game's own hit is given this long before the life is written (coop_objects.cpp's PvP hit wait, which uses this
// constant): phase 4's free reaction pass for a boomerang's stun lasts as long.
inline constexpr std::uint64_t kPvpHitWaitMs = 400;
// The Player's Paralyze action verb (Player.scheduler.reactionparalyze's ExecuteBSASetActionVerb immediate; the
// game's ActionVerb enum InterruptParalyze, coop_enemy_forms_game.h kInterruptVerbs, reports/down-crawl-b.md:76).
inline constexpr std::int32_t kParalyze = 149;
inline constexpr std::int32_t kWait = CoopDbno::Body::verb::kWait;  // 40, as the crawl gets up
// InterruptGuard: the shield (coop_enemy_forms_game.h's list comment). A button's verb: skipped while stunned.
inline constexpr std::int32_t kGuard = 142;
// N1 (the game may end Paralyze by itself before kStunMs): the game's own shock lasts ElectricShockDurationFrame 60
// (Player ConditionParam, design fact 4), 1 s at 60 fps. From kReaskMs after Paralyze was taken, the game's own Walk /
// Wait on our slot asks it again while time is left (at most once in a 2 s stun). Before that a Walk / Wait is only
// skipped: whether the scheduler asks them every frame during our Paralyze is not known (N1), and asking Paralyze
// again restarts its pose, so never more often than the game's own shock lasts.
inline constexpr std::uint64_t kReaskMs = 1000;
// A real refusal (an answer other than taken or slot busy) this many times in a row ends the round: the game does not
// take Paralyze where our Link is (never asked for ever).
inline constexpr int kMaxRefusals = 6;
inline constexpr std::uint64_t kAnswerTaken = CoopBossNative::addr::kActionTaken;      // 0
inline constexpr std::uint64_t kAnswerBusy = CoopBossNative::addr::kActionSlotBusy;    // 3: the slot took one

// fix-owner8-form-attacks (owner 12-09: "Ice attacks dont freeze, redead freeze has no effects or does anything to
// players"): a round holds one of the Player's own status reactions, each the verb his reaction scheduler asks
// (Player.scheduler.reaction{paralyze,sleepparalysis,frozen,combust}.module, ExecuteBSASetActionVerb) for as long as
// his ConditionParam keeps that state (Player_Base.pack.zs Player.game__component__ConditionParam: ElectricShock 60,
// SleepParalysis 210, Frozen 65, Burn 65 frames), ended by the verb the game itself plays out of it (BreakFrozen out of
// the ice, Wait else). A Foe copy's hit takes Link's hearts as the game's own hit (A3m) but no state comes with it, and
// the ReDead scream's replayed no-life hit froze nobody (owner 12-09 g2: "our Link plays 'LockOnWait' 0.5 s after
// P1's scream hit (NOT frozen)"): the state is asked here as the nut's Paralyze is (proven: "Paralyze asked -> 0").
enum class Reaction : std::uint8_t { paralyze, sleep_paralysis, frozen, burning };
inline constexpr std::int32_t kCombust = 147;         // InterruptCombust (Player.scheduler.reactioncombust 'Burning')
inline constexpr std::int32_t kFrozen = 148;          // InterruptFrozen (Player.scheduler.reactionfrozen 'Frozen')
inline constexpr std::int32_t kSleepParalysis = 239;  // InterruptSleepParalysis (the ReDead / Gibdo scream's)
inline constexpr std::int32_t kBreakFrozen = 86;      // BreakFrozen (Player.scheduler.breakfrozen: out of the ice)
// The game's frames at 60 a second, on the steady clock (fact 15: never counted in frames), rounded up.
constexpr std::uint64_t FramesMs(std::uint64_t frames) { return (frames * 1000 + 59) / 60; }
inline constexpr std::uint64_t kSleepParalysisFrames = 210;  // ConditionParam SleepParalysisDurationFrame
inline constexpr std::uint64_t kFrozenFrames = 65;           // ConditionParam FrozenDurationFrame
inline constexpr std::uint64_t kBurnFrames = 65;             // ConditionParam BurnDurationFrame
struct ReactionRule {
    std::int32_t verb = 0;        // asked (and asked again on the ground after a world verb)
    std::uint64_t hold_ms = 0;    // held this long
    std::uint64_t reask_ms = 0;   // asked again after the game's Walk / Wait from this long after taken (N1)
    std::int32_t end_verb = 0;    // asked once at the end by time (or PvP off) of a Link round
    const char* name = "";
};
constexpr ReactionRule RuleOf(Reaction r) {
    switch (r) {
    case Reaction::paralyze: break;
    case Reaction::sleep_paralysis:
        return {kSleepParalysis, FramesMs(kSleepParalysisFrames), FramesMs(kSleepParalysisFrames), kWait, "SleepParalysis"};
    case Reaction::frozen:
        return {kFrozen, FramesMs(kFrozenFrames), FramesMs(kFrozenFrames), kBreakFrozen, "Frozen"};
    case Reaction::burning:
        return {kCombust, FramesMs(kBurnFrames), FramesMs(kBurnFrames), kWait, "Combust"};
    }
    return {kParalyze, kStunMs, kReaskMs, kWait, "Paralyze"};  // (the nut's, the boomerang's, the hook's: as before)
}
static_assert(RuleOf(Reaction::paralyze).hold_ms == 2000 && RuleOf(Reaction::sleep_paralysis).hold_ms == 3500 &&
              RuleOf(Reaction::frozen).hold_ms == 1084 && RuleOf(Reaction::burning).hold_ms == 1084);

constexpr bool InterruptVerb(std::int32_t v) {
    for (const std::int32_t i : CoopEnemyFormsGame::kInterruptVerbs) {
        if (i == v) {
            return true;
        }
    }
    return false;
}
// A verb a player's own button asks (skipped while stunned, never passed).
constexpr bool InputVerb(std::int32_t v) { return v == kGuard; }
// The game's own requests on our slot that run during a stun: the world's (kPassVerbs) and the body's reactions.
constexpr bool StunPasses(std::int32_t v) {
    return !InputVerb(v) && (CoopDbno::Body::Passes(v) || CoopEnemyFormsGame::WorldVerb(v));
}
// ... and of those, the ones that end it at once (no Wait after): every Interrupt* verb but the round's own reaction
// (Paralyze for the nut's).
constexpr bool StunEnds(std::int32_t v, std::int32_t own = kParalyze) {
    return v != own && !InputVerb(v) && InterruptVerb(v);
}
static_assert(StunEnds(kParalyze, kFrozen) && !StunEnds(kFrozen, kFrozen) && !StunEnds(kSleepParalysis, kSleepParalysis));
static_assert(StunEnds(166, kFrozen));  // InterruptFrozenBreak: a hit breaks the ice, as the game's own
static_assert(StunPasses(134) && StunPasses(135) && StunPasses(136) && StunEnds(134) && StunEnds(136));
static_assert(StunPasses(kParalyze) && !StunEnds(kParalyze));
static_assert(StunPasses(33) && !StunEnds(33) && StunPasses(32) && !StunEnds(32));  // Fall, Land: the world
static_assert(StunEnds(159) && StunEnds(141) && StunEnds(156));  // PreEvent, PreDie, PreAbyss
static_assert(!StunPasses(kGuard) && !StunEnds(kGuard) && !StunPasses(kWait) && !StunPasses(1));

// No new stun while one runs and for kStunMs after it ended (steady ms).
class StunMercy {
public:
    bool Refuses(std::uint64_t now_ms) const { return ended_ms_ && now_ms < *ended_ms_ + kStunMs; }
    void Ended(std::uint64_t now_ms) { ended_ms_ = now_ms; }
    void Reset() { ended_ms_.reset(); }

private:
    std::optional<std::uint64_t> ended_ms_;
};

enum class End : std::uint8_t { none, time, verb, down, scene, pvp_off, form, refused, lifted, struck };
// Who is held: our Link (Paralyze asked, phase 1) or our enemy form (its input door shut, phase 2).
enum class Mode : std::uint8_t { link, form };
inline const char* EndName(End e) {
    switch (e) {
    case End::none: return "not ended";
    case End::time: return "time";
    case End::verb: return "a reaction verb passed";
    case End::down: return "down";
    case End::scene: return "scene";
    case End::pvp_off: return "PvP off";
    case End::form: return "our form on";
    case End::refused: return "the game refused Paralyze";
    case End::lifted: return "lifted by another player";
    case End::struck: return "our form was struck";
    }
    return "?";
}

// What the action verb wrap does with one of the game's own requests on our Link.
enum class Gate : std::uint8_t {
    leave,  // no stun on, or another slot: the game's own as always (the wrap goes on)
    pass,   // runs (the stun's pass list)
    skip,   // skipped, answered as taken (the slot stays free for our Paralyze)
};

// One stun round of our Link. Not thread-safe: the game part holds its lock around every call.
class Round {
public:
    struct Ended {
        End why = End::none;
        std::int32_t verb = 0;     // End::verb: the verb that ended it
        std::uint64_t after_ms = 0;
        std::uint8_t attacker = 0;
        std::uint32_t seq = 0;
        Mode mode = Mode::link;  // at the end
    };
    struct Counts {
        std::uint64_t asked = 0;    // our Paralyze asks
        std::uint64_t taken = 0;    // ... answered taken
        std::uint64_t busy = 0;     // ... answered 3 (asked again next frame)
        std::uint64_t refused = 0;  // ... answered anything else
        std::uint64_t skipped = 0;  // the game's own requests skipped on our slot
        std::uint64_t passed = 0;   // ... let through (StunPasses) with the round going on
        std::uint64_t reasks = 0;   // Paralyze asked again after the game's Walk / Wait (N1)
        std::uint64_t input_skipped = 0;  // a button's verb (Guard) skipped
        std::uint64_t waits = 0;    // the Wait asks at the end
        std::uint64_t form_gone = 0;  // a form round turned into a Link round (phase 2)
        std::uint64_t free_reactions = 0;  // the boomerang hit's flinch passed without ending it (phase 4)
    };

    // A nut's stun for our Link (or, `mode` form, our enemy form) from now. False: refused (one runs, or StunMercy).
    // `after_hit` (phase 4, the boomerang): the hit's own flinch passes once within kPvpHitWaitMs.
    // fix-owner8-form-attacks: `reaction`, the Player state it holds (RuleOf).
    bool Start(std::uint64_t now_ms, std::uint8_t attacker, std::uint32_t seq, Mode mode = Mode::link,
               bool after_hit = false, Reaction reaction = Reaction::paralyze) {
        if (Refuses(now_ms)) {
            return false;
        }
        on_ = true;
        reaction_ = reaction;
        rule_ = RuleOf(reaction);
        mode_ = mode;
        after_hit_ = after_hit;
        free_used_ = false;
        start_ms_ = now_ms;
        attacker_ = attacker;
        seq_ = seq;
        held_ = false;
        reask_due_ = false;
        airborne_ = false;
        refusals_ = 0;
        taken_ms_ = 0;
        wait_due_ = false;
        input_noted_ = false;
        return true;
    }
    bool On() const { return on_; }
    // The form's input door is shut (a form round on).
    bool FormHeld() const { return on_ && mode_ == Mode::form; }
    Mode mode() const { return mode_; }
    Reaction reaction() const { return reaction_; }
    const ReactionRule& rule() const { return rule_; }
    // Phase 2: our form went off while a form round is on (a swap back to Link): the round goes on as a Link round for
    // the time left (Paralyze asked at the next Frame).
    void FormGone() {
        if (on_ && mode_ == Mode::form) {
            mode_ = Mode::link;
            held_ = false;
            airborne_ = false;
            reask_due_ = false;
            ++counts_.form_gone;
        }
    }
    // Phase 2: a damaging strike on our form during a form round (its flinch, CoopEnemyFormsGame::AskReaction): the
    // round ends, as a reaction verb ends a Link round. False: no form round on.
    bool Struck(std::uint64_t now_ms) {
        if (!on_ || mode_ != Mode::form) {
            return false;
        }
        Finish(End::struck, now_ms, false);
        return true;
    }
    bool Refuses(std::uint64_t now_ms) const { return on_ || mercy_.Refuses(now_ms); }
    std::uint64_t StartMs() const { return start_ms_; }
    bool Held() const { return held_; }

    // One of the game's own requests on our Link: `our_slot` = on the slot our Paralyze takes (the scheduler's main
    // slot, learnt from its Walk / Wait); `ground` = Walk (1) or Wait (40).
    Gate OnGame(std::int32_t verb, bool our_slot, bool ground, std::uint64_t now_ms) {
        if (!on_ || !our_slot || mode_ == Mode::form) {  // (a form round asks nothing of our hidden Link)
            return Gate::leave;
        }
        if (verb == rule_.verb) {
            // The game's own reaction (its reaction scheduler): it runs, the round goes on (it holds him too).
            slot_taken_ = true;
            ++counts_.passed;
            return Gate::pass;
        }
        if (InputVerb(verb)) {
            ++counts_.skipped;
            ++counts_.input_skipped;
            return Gate::skip;
        }
        if (StunEnds(verb, rule_.verb)) {
            slot_taken_ = true;
            if (after_hit_ && !free_used_ && now_ms < start_ms_ + kPvpHitWaitMs) {
                // phase 4: the boomerang hit's own flinch: it runs, then Paralyze is asked again on the ground
                free_used_ = true;
                airborne_ = true;
                held_ = false;
                ++counts_.passed;
                ++counts_.free_reactions;
                return Gate::pass;
            }
            Finish(End::verb, now_ms, false, verb);
            return Gate::pass;
        }
        if (StunPasses(verb)) {
            // The world moves our Link (a fall, a landing, water): it runs; Paralyze is asked again on the ground.
            slot_taken_ = true;
            airborne_ = true;
            held_ = false;
            ++counts_.passed;
            return Gate::pass;
        }
        if (ground) {
            if (airborne_) {
                airborne_ = false;  // back on the ground: Paralyze is asked (next frame) while time is left
            } else if (held_ && now_ms >= taken_ms_ + rule_.reask_ms) {
                reask_due_ = true;
            }
        }
        ++counts_.skipped;
        return Gate::skip;
    }

    // Once a frame, before any ask (the caller's first step): the verb to ask our Link now, or nothing. Ends the round
    // by time (then asks Wait once).
    std::optional<std::int32_t> Frame(std::uint64_t now_ms) {
        const bool held_back = std::exchange(slot_taken_, false);
        if (wait_due_) {
            wait_due_ = false;
            ++counts_.waits;
            return end_verb_;
        }
        if (!on_) {
            return std::nullopt;
        }
        if (now_ms >= start_ms_ + rule_.hold_ms) {
            const bool link = mode_ == Mode::link;
            Finish(End::time, now_ms, false);
            if (!link) {
                return std::nullopt;  // (a form round: Link is hidden, nothing to get up from)
            }
            ++counts_.waits;
            return rule_.end_verb;
        }
        if (mode_ == Mode::form) {
            return std::nullopt;  // (the form's input door holds it; nothing is asked)
        }
        if (airborne_ || held_back) {
            return std::nullopt;  // in the air, or the game's own request took the slot this frame
        }
        if (!held_ || reask_due_) {
            if (held_) {
                ++counts_.reasks;
            }
            reask_due_ = false;
            ++counts_.asked;
            return rule_.verb;
        }
        return std::nullopt;
    }

    // The game's answer to our ask of `verb`.
    void Answer(std::int32_t verb, std::uint64_t result, std::uint64_t now_ms) {
        if (verb != rule_.verb || !on_ || mode_ != Mode::link) {
            return;
        }
        if (result == kAnswerTaken) {
            held_ = true;
            taken_ms_ = now_ms;
            refusals_ = 0;
            ++counts_.taken;
        } else if (result == kAnswerBusy) {
            ++counts_.busy;  // the slot took a request this frame: asked again next frame
        } else {
            ++counts_.refused;
            if (++refusals_ >= kMaxRefusals) {
                Finish(End::refused, now_ms, false);
            }
        }
    }

    // Ended from outside: down, scene change, PvP off (asks Wait: he gets up), our form on.
    void Stop(End why, std::uint64_t now_ms) {
        if (on_) {
            Finish(why, now_ms, why == End::pvp_off && mode_ == Mode::link);
        }
    }

    // The round's end, once (for the log line).
    std::optional<Ended> TakeEnded() { return std::exchange(ended_, std::nullopt); }
    // The first button verb skipped this round (for one log line).
    bool TakeInputNote() {
        if (input_noted_ || counts_.input_skipped == 0) {
            return false;
        }
        input_noted_ = true;
        return true;
    }
    const Counts& counts() const { return counts_; }
    void Reset() {
        *this = Round{};
    }

private:
    void Finish(End why, std::uint64_t now_ms, bool wait, std::int32_t verb = 0) {
        on_ = false;
        held_ = false;
        reask_due_ = false;
        airborne_ = false;
        wait_due_ = wait;
        end_verb_ = rule_.end_verb;
        mercy_.Ended(now_ms);
        ended_ = Ended{why, verb, now_ms >= start_ms_ ? now_ms - start_ms_ : 0, attacker_, seq_, mode_};
    }

    bool on_ = false;
    Mode mode_ = Mode::link;
    Reaction reaction_ = Reaction::paralyze;
    ReactionRule rule_ = RuleOf(Reaction::paralyze);
    std::int32_t end_verb_ = kWait;  // the verb wait_due_ asks (the ended round's end_verb)
    bool after_hit_ = false;  // phase 4: a boomerang's stun (one free reaction pass)
    bool free_used_ = false;
    std::uint64_t start_ms_ = 0;
    std::uint8_t attacker_ = 0;
    std::uint32_t seq_ = 0;
    bool held_ = false;        // our Paralyze (or the game's own) is his action
    bool reask_due_ = false;   // N1: asked again next frame
    bool airborne_ = false;    // a world verb ran: wait for the ground
    bool slot_taken_ = false;  // the game's own request ran on our slot since the last Frame
    bool wait_due_ = false;    // ask end_verb_ (Wait, or BreakFrozen) at the next Frame
    bool input_noted_ = false;
    int refusals_ = 0;
    std::uint64_t taken_ms_ = 0;
    StunMercy mercy_;
    std::optional<Ended> ended_;
    Counts counts_;
};

// test-owner-fix-revert-proof-0141: ShowLooks' (coop_pvp_stun_game.cpp) rule for the blue stun look on our Link, moved
// here unchanged: our Link's round only, and only a Paralyze round (fix-owner8-form-attacks: a scream, the ice and the
// fire are the game's own reaction poses, no look of ours on them).
inline bool LinkStunLook(const Round& r) {
    return r.On() && r.mode() == Mode::link && r.reaction() == Reaction::paralyze;
}

}  // namespace CoopPvpStun
