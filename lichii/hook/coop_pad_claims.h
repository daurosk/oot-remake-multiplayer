// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-form-buttons-0143 phase 2: "one thing at a time" between the enemy forms and down but not out's revive, as
// pure rules (R3-R5a, one function each) and the two claims they read across threads. The forms' pad hook
// (CoopEnemyFormsGame::OnPad) publishes "the strip is open"; down but not out's frame (CoopDbno::Frame) publishes
// "the revive hold counts" (Reviver::Out::holding: B held on a downed teammate in reach). Each side reads the other's
// claim one pad read or one frame late at most: one B or one stick read may slip through at a change (accepted).
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace CoopPadClaims {

// R3: the forms button is not armed while the revive hold counts (CoopEnemyForms::ArmWorld::reviving): a hold begun
// then is the game's as it comes, no strip.
constexpr bool OpenerArmed(bool armed, bool reviving) {
    return armed && !reviving;
}

// fix-trial-swap-opens-picks-0152: the swap strip is not armed while a card of the Trial of Courage is open. The card
// holds the whole pad, so an open strip (a pick that came in the read it opened) would read the forms button as let go
// and take the slot under its cursor; unarmed it closes with no pick. (The other way round, no pick opens while the
// strip is up: CoopRogueLevels Step's `held`.)
constexpr bool StripArmed(bool armed, bool card_open) {
    return armed && !card_open;
}

// R4: a form gets no input while a nut's stun holds it OR while its player's revive hold counts: ONE no-input path
// (CoopEnemyFormsGame::OnPad's stun branch), so the camera, ZL (and its lead-in) and the pause buttons stay.
constexpr bool FormFrozen(bool stun, bool revive_held) {
    return stun || revive_held;
}

// R5a: with the swap strip open, B is the strip's cancel: the revive does not count it and ReviverPad leaves the
// read alone (B goes on to the forms' hook, which closes the strip).
constexpr bool ReviveButton(bool b, bool strip_open) {
    return b && !strip_open;
}

// R5a, the whole press: a B press seen with the strip open stays the strip's until let go, so the cancel that closed
// the strip does not start the ring on the next read while still held (review-build-form-buttons-0143-p2). One per
// pad hook (CoopDbno::OnPad, pad thread only).
class ReviveGate {
public:
    bool Step(bool b, bool strip_open) {
        if (!b) {
            strip_b_ = false;
        } else if (strip_open) {
            strip_b_ = true;
        }
        return ReviveButton(b, strip_b_);
    }

private:
    bool strip_b_ = false;
};

// R5b: LICHII_COOP_VOICE_PAD naming the forms button (`opener_bit`, CoopEnemyForms::OpenerBit) while the forms are
// on: push to talk is the key only (one log line, CoopVoice's frame). The pad button the voice reads, or 0.
constexpr std::uint64_t VoicePadBit(std::uint64_t pad, std::uint64_t opener_bit, bool forms_on) {
    return forms_on && pad == opener_bit ? 0 : pad;
}

// The claims. A claim not refreshed within kFreshMs reads false (a frame that stopped running, co-op ended).
inline constexpr std::uint64_t kFreshMs = 250;

inline std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

// A claim with its time: true only while refreshed within kFreshMs (pure: the caller gives the clock).
class Claim {
public:
    void Set(bool on, std::uint64_t now_ms) { until_.store(on ? now_ms + kFreshMs : 0, std::memory_order_release); }
    bool On(std::uint64_t now_ms) const { return now_ms < until_.load(std::memory_order_acquire); }

private:
    std::atomic<std::uint64_t> until_{0};
};

inline Claim& StripOpenClaim() {
    static Claim c;
    return c;
}
inline Claim& ReviveHeldClaim() {
    static Claim c;
    return c;
}
inline Claim& CardOpenClaim() {
    static Claim c;
    return c;
}

// Pad thread (forms): the strip shows / does not, each read. Any thread reads.
inline void SetStripOpen(bool open) { StripOpenClaim().Set(open, NowMs()); }
inline bool StripOpen() { return StripOpenClaim().On(NowMs()); }
// Game frame (down but not out): our revive hold counts / does not, each frame. Any thread reads.
inline void SetReviveHeld(bool held) { ReviveHeldClaim().Set(held, NowMs()); }
inline bool ReviveHeld() { return ReviveHeldClaim().On(NowMs()); }
// Pad thread, right before the forms' OnPad of the same read: a card of the Trial of Courage (the power pick or the
// result) is open. Read by that OnPad only, so never a read late.
inline void SetCardOpen(bool open) { CardOpenClaim().Set(open, NowMs()); }
inline bool CardOpen() { return CardOpenClaim().On(NowMs()); }

}  // namespace CoopPadClaims
