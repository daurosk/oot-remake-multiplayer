// SPDX-License-Identifier: GPL-3.0-or-later
// The real second Player's input on the wire (docs/native-player.md, step 2; PLAYER_INPUT, protocol type 550).
//
// coop_player_input.h's Wraps keep what the local Link read each game frame (TakeLocal) and give another
// player's Link its frames (Receive). This file is what goes between them, with no game and no network code:
//   - Sender: the local frames, numbered (the sequence), each sent in two messages in a row (the samples
//     channel drops some), at most kMaxFrames a message;
//   - Receiver: per player, the frames not given yet (by the sequence), so a repeated frame never presses a
//     button twice;
//   - the move stick is pushed against the sender's camera: ViewOf reads a camera's ground directions from its
//     matrix, Restick puts the stick into ours (the same direction in the world, no handedness assumed);
//   - only the move stick is sent and given (ForCopy): no button, and never the camera stick (our camera's).
//   - design-native-copies-uses-0144 U1 (LICHII_COOP_LIVE_USES, on unless 0/off): the button words are sent and kept
//     (never the camera stick), and ConfirmGate is the ONE place a copy gets a button: an edge is given only when that
//     player's own game shows it took a use of an enabled family (their sampled AS command enters it within
//     kConfirmMs); every other edge and level is dropped. Off: no word is sent or given, as before.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/protocol/messages.hpp"
#include "coop_player_input.h"

namespace CoopNativeInput {

namespace proto = coop::protocol;
using CoopPlayerInput::Frame;

// Right (x, z) then forward (x, z), each of length 1 on the ground; all zero: no camera.
using View = std::array<float, 4>;

// A camera's ground directions from its world-to-clip matrix (row-major, clip = m * p, as CoopCamera hands it):
// the picture's right is the way clip x grows (row 0), forward the way clip w grows (row 3). Nothing for a
// camera looking straight down or a broken matrix.
inline std::optional<View> ViewOf(const std::array<float, 16>& m) {
    const float rx = m[0], rz = m[2], fx = m[12], fz = m[14];
    const float rl = std::sqrt(rx * rx + rz * rz), fl = std::sqrt(fx * fx + fz * fz);
    if (!std::isfinite(rl) || !std::isfinite(fl) || rl < 1e-6f || fl < 1e-6f) return std::nullopt;
    return View{rx / rl, rz / rl, fx / fl, fz / fl};
}

inline bool HasView(const View& v) { return v[0] != 0.0f || v[1] != 0.0f || v[2] != 0.0f || v[3] != 0.0f; }

// The move stick (x right, y up) pushed against `theirs`, as the same ground direction against `ours`. Either
// view missing (or the two axes of ours in a line): the stick as it came. The length is kept, at most 1.
inline void Restick(Frame& f, const View& theirs, const View& ours) {
    if (!HasView(theirs) || !HasView(ours)) return;
    const float sx = f.sticks[0], sy = f.sticks[1];
    const float wx = sx * theirs[0] + sy * theirs[2];
    const float wz = sx * theirs[1] + sy * theirs[3];
    // a * right + b * forward = w (ours)
    const float det = ours[0] * ours[3] - ours[2] * ours[1];
    if (std::fabs(det) < 1e-4f) return;
    float a = (wx * ours[3] - ours[2] * wz) / det;
    float b = (ours[0] * wz - wx * ours[1]) / det;
    const float len = std::sqrt(a * a + b * b), want = std::sqrt(sx * sx + sy * sy);
    if (len > 1e-6f) {
        const float k = std::fmin(want, 1.0f) / len;
        a *= k;
        b *= k;
    }
    f.sticks[0] = std::fmax(-1.0f, std::fmin(1.0f, a));
    f.sticks[1] = std::fmax(-1.0f, std::fmin(1.0f, b));
}

// What another player's Link may get of a frame: its move stick only (CoopPlayerInput::MovementOnly): no button
// (a door, a talk, the Ocarina, an item of this game's save), and never the camera stick (our camera's).
inline Frame ForCopy(const Frame& f) { return CoopPlayerInput::MovementOnly(f); }

// U1: what goes on the wire and into a copy's queue with live uses on: the words and the move stick, never the camera
// stick. Only ConfirmGate::Give lets a word reach the copy (CoopPlayerInput::Wraps::SetGive).
inline Frame WithWords(Frame f) {
    f.sticks[2] = 0.0f;
    f.sticks[3] = 0.0f;
    return f;
}

// LICHII_COOP_LIVE_USES: on unless 0/off (=0: today, no word sent or given). Read once.
inline bool LiveUsesSwitch() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_LIVE_USES");
        if (v == nullptr) return true;
        const std::string_view s(v);
        return !(s == "0" || s == "off" || s == "OFF" || s == "Off");
    }();
    return on;
}

// ---- U1: the live uses (design-native-copies-uses-0144 section 4.3, names from N-U1) ----------------------------
// The families of the Player's AS commands (AS/Player_Child and Player_Adult.root.asb: one 471-command table for both
// ages; read-native-copies-uses-0144 N-U1). Only slot 0 is sampled: a use done while walking plays its *Upper twin on
// the upper slot with slot 0 "Move", so no family is seen and it stays on the plain-move path (no button given).
// U4 adds spin (charge), jump (jump attack) and hammer (the pound's own commands); U3 bow (bow and slingshot)
// and hookshot.
enum class Use : std::uint8_t {
    none = 0, roll = 1, guard = 2, sword = 3, spin = 4, jump = 5, hammer = 6, bow = 7, hookshot = 8
};
inline constexpr std::size_t kUseCount = 9;
struct LiveUse {
    std::string_view command;
    Use use;
};
inline constexpr LiveUse kLiveUses[] = {
    // Roll: Rolling (no end command; SideStep/SideStepLand/BackFlip are the Z-target dodges: no family).
    {"Rolling", Use::roll},
    // Shield: CrouchGuard(+FailHit), GuardFailHit, GuardBreak (GuardBeam* = mirror beam, GuardNayru* = Nayru's: never).
    {"CrouchGuard", Use::guard},
    {"CrouchGuardFailHit", Use::guard},
    {"GuardFailHit", Use::guard},
    {"GuardBreak", Use::guard},
    // Sword swings (hammer and stick swings hang under the same commands: U4 tells them apart by the item).
    {"CutS1", Use::sword},
    {"CutS2", Use::sword},
    {"CutS3", Use::sword},
    {"CutS4", Use::sword},
    {"CutS5", Use::sword},
    {"CutSF", Use::sword},
    {"CutReverse", Use::sword},
    {"CutReverseQuick", Use::sword},
    {"StepCut", Use::sword},
    {"StepCutApproach", Use::sword},
    {"SwordStopped", Use::sword},
    // U4 (N-U1 names). Spin / charge: held B after a swing or the stick turn (one chain with the swing, Chained).
    {"ChargeWait", Use::spin},
    {"ChargeMove", Use::spin},
    {"ChargeAttack", Use::spin},
    {"ChargeAttackReverse", Use::spin},
    // Jump attack (A while Z-targeting; the CutAfter* pair is the swing it lands into).
    {"CutJumpSt", Use::jump},
    {"CutJumpEd", Use::jump},
    {"CutJumpLand", Use::jump},
    {"CutAfterJumpSt", Use::jump},
    {"CutAfterLand", Use::jump},
    // Hammer only: the pound's after-hit and the swing that finds no ground (its swings are the CutS* above).
    {"CutHammerAfter", Use::hammer},
    {"CutHammerNoGround", Use::hammer},
    // Never a family: DekuStickIgnition (no press starts it: the stick touches a fire, and the copy's stick twin is
    // chemical NoHit, so it cannot light here; their donor shows it); DekuNutThrow (N-U2: the nut's create was not
    // traced, so it cannot be refused without a game patch: the nut throw stays their donor's and their nut the
    // owner's stand-in); BoomerangThrow / BoomerangCatch (the thrown thing is the worn Weapon_Boomerang itself: a copy's
    // throw would fly its own beside the stand-in CoopShot_Boomerang that flies their real path, two boomerangs for one
    // throw: their donor's); the Stick swings are CutS* with the stick twin in hand.
    // U3 (N-U1 names). Bow and slingshot: one Bow* family (first-person aim has no slot-0 command: BowAim is a node).
    {"BowCharge", Use::bow},
    {"BowReLoad", Use::bow},
    {"BowShoot", Use::bow},
    // Hookshot / Longshot (pull-to-tip: the copy has no tip of its own here, its HookshotMove misses: donor).
    {"HookshotShoot", Use::hookshot},
    {"HookshotAimEd", Use::hookshot},
    {"HookshotCancel", Use::hookshot},
    {"HookshotHit", Use::hookshot},
    {"HookshotMove", Use::hookshot},
    {"HookshotMoveEd", Use::hookshot},
    {"HookshotReturn", Use::hookshot},
    {"HookshotStings", Use::hookshot},
    {"HookshotCatch", Use::hookshot},
};
inline Use UseOf(std::string_view command) {
    for (const LiveUse& u : kLiveUses) {
        if (u.command == command) return u.use;
    }
    return Use::none;
}
inline const char* UseName(Use u) {
    switch (u) {
        case Use::roll: return "roll";
        case Use::guard: return "guard";
        case Use::sword: return "sword";
        case Use::spin: return "spin";
        case Use::jump: return "jump";
        case Use::hammer: return "hammer";
        case Use::bow: return "bow";
        case Use::hookshot: return "hookshot";
        default: return "none";
    }
}

// The families a weapon swings in (U4): the swing's piece carries the hit (N-U3), so each needs every hit-carrying piece
// worn on the copy to be its harmless _CopyGear twin (CoopPuppet::ArmedHarmless).
constexpr bool Armed(Use u) { return u == Use::sword || u == Use::spin || u == Use::jump || u == Use::hammer; }
// The families whose own feel (the pound's and the spin's camera shake, rumble) would reach our pad and camera: live
// only while this game refuses a copy's feel requests (hookshot's copy ctx phase 2, coop_copy_feel.h: FeelGuardOn).
constexpr bool NeedsFeelGuard(Use u) { return u == Use::spin || u == Use::jump || u == Use::hammer; }
// One chain: a swing that becomes a charge, a jump attack that lands into a swing, a hammer swing into its pound. The
// game goes from one to the next on the SAME press (B held), so the press already given and its held level carry over:
// no new edge is needed and nothing is released between them.
constexpr bool Chained(Use a, Use b) { return a != Use::none && b != Use::none && (a == b || (Armed(a) && Armed(b))); }

// U4: the copy feel guard, set by the runtime that has it (hookshot: copy ctx on + refuse on + the three feel wraps
// installed; else off, and the NeedsFeelGuard families stay their donor's), and the feel requests it refused in a
// copy's update (any copy: the Planner's live use line takes them while one of its armed uses is live). Any thread.
inline std::atomic<bool>& FeelGuardOn() {
    static std::atomic<bool> on{false};
    return on;
}
inline std::atomic<std::uint32_t>& FeelRefused() {
    static std::atomic<std::uint32_t> n{0};
    return n;
}

// ---- U3: shots (design-native-copies-uses-0144 U3; read-native-copies-uses-0144 N-U2, N-U4) ------------
// Bow and slingshot share one Bow* family (told apart only by their item, PLAYER_EQUIP 18) and the hookshot has its
// own: what they fire is woken by the shoot node in the copy's own update (N-U2), so each is live only while this game
// refuses a copy's shoot node (hookshot patches-v4 0082, wrap 62: ShotGuardOn, set by the runtime that has it) AND
// their aim is allowed: whether a copy's aim moves OUR camera (N-U4) is not proven, so LiveAimOn is off until a play
// proves it (LICHII_COOP_LIVE_AIM=1 turns it on to take the count; kAimProven the default).
constexpr bool Shoots(Use u) { return u == Use::bow || u == Use::hookshot; }
inline constexpr bool kAimProven = false;  // N-U4: true once a play proved it (then the switch's default is on)
// LICHII_COOP_LIVE_AIM's text: 1/on on, 0/off off, anything else (unset) kAimProven.
inline bool AimSwitchFrom(const char* v) {
    if (v == nullptr) return kAimProven;
    const std::string_view s(v);
    if (s == "1" || s == "on" || s == "ON" || s == "On") return true;
    if (s == "0" || s == "off" || s == "OFF" || s == "Off") return false;
    return kAimProven;
}
// Tests force it (0/1); -1: the switch (read once).
inline std::atomic<int>& LiveAimForce() {
    static std::atomic<int> f{-1};
    return f;
}
inline bool LiveAimOn() {
    const int f = LiveAimForce().load(std::memory_order_relaxed);
    if (f >= 0) return f != 0;
    static const bool on = AimSwitchFrom(std::getenv("LICHII_COOP_LIVE_AIM"));
    return on;
}
// Set by hookshot (copy ctx on + refuse on + the shoot node and actor update wraps in + the shot row refusing); off on
// any runtime without them (the Bow*/Hookshot* families then stay their donor's). Any thread.
inline std::atomic<bool>& ShotGuardOn() {
    static std::atomic<bool> on{false};
    return on;
}
inline bool ShotsLive() { return ShotGuardOn().load(std::memory_order_relaxed) && LiveAimOn(); }
// N-U4's count: bit n = player n's real Player plays a Shoots use live now (Planner::LiveUse).
inline std::atomic<std::uint32_t>& AimingCopies() {
    static std::atomic<std::uint32_t> bits{0};
    return bits;
}

// N-U4 (log only): does a copy's aim move OUR camera? Hookshot's PlayerCamera switcher wrap (patch 0064, v4 0014)
// hands each update of our PlayerCamera's switcher its state word ([[camera+0x270]+0x360]+0x7d0, the u64 flags the
// switcher picks its camera type from); a change of that word is counted apart for updates while a copy aims
// (AimingCopies != 0) and while none does, with the bits that changed. Watching only while a copy CAN aim (LiveAimOn
// and ShotGuardOn). Word: the game's thread; Line: the frame step.
class AimWatch {
public:
    static constexpr std::uint64_t kLineMs = 5000;
    struct Counts {
        std::uint64_t aim_frames = 0, aim_changes = 0, aim_bits = 0, other_changes = 0, other_bits = 0;
    };
    static bool Watching() { return LiveAimOn() && ShotGuardOn().load(std::memory_order_relaxed); }
    void Word(std::uint64_t word, bool copy_aiming) {
        const std::uint64_t last = last_.exchange(word, std::memory_order_relaxed);
        const bool had = seen_.exchange(true, std::memory_order_relaxed);
        if (copy_aiming) aim_frames_.fetch_add(1, std::memory_order_relaxed);
        if (!had || last == word) return;
        if (copy_aiming) {
            aim_changes_.fetch_add(1, std::memory_order_relaxed);
            aim_bits_.fetch_or(last ^ word, std::memory_order_relaxed);
        } else {
            other_changes_.fetch_add(1, std::memory_order_relaxed);
            other_bits_.fetch_or(last ^ word, std::memory_order_relaxed);
        }
    }
    Counts Now() const {
        return {aim_frames_.load(std::memory_order_relaxed), aim_changes_.load(std::memory_order_relaxed),
                aim_bits_.load(std::memory_order_relaxed), other_changes_.load(std::memory_order_relaxed),
                other_bits_.load(std::memory_order_relaxed)};
    }
    // At most every kLineMs, and only when a copy aimed since the last line: the totals since the start.
    std::optional<std::string> Line(std::uint64_t now_ms) {
        if (now_ms - line_ms_ < kLineMs) return std::nullopt;
        const Counts c = Now();
        if (c.aim_frames == said_frames_) return std::nullopt;
        line_ms_ = now_ms;
        said_frames_ = c.aim_frames;
        char text[320];
        std::snprintf(text, sizeof text,
                      "live use: aim camera watch (N-U4, LICHII_COOP_LIVE_AIM): a copy aimed %llu camera updates, our "
                      "camera's state word changed %llu times then (bits %#llx); %llu times while none aimed (bits "
                      "%#llx)",
                      static_cast<unsigned long long>(c.aim_frames), static_cast<unsigned long long>(c.aim_changes),
                      static_cast<unsigned long long>(c.aim_bits), static_cast<unsigned long long>(c.other_changes),
                      static_cast<unsigned long long>(c.other_bits));
        return std::string(text);
    }
    void Reset() {
        last_ = 0;
        seen_ = false;
        aim_frames_ = aim_changes_ = aim_bits_ = other_changes_ = other_bits_ = 0;
        line_ms_ = said_frames_ = 0;
    }

private:
    std::atomic<std::uint64_t> last_{0};
    std::atomic<bool> seen_{false};
    std::atomic<std::uint64_t> aim_frames_{0}, aim_changes_{0}, aim_bits_{0}, other_changes_{0}, other_bits_{0};
    std::uint64_t line_ms_ = 0;      // (the frame step's thread only)
    std::uint64_t said_frames_ = 0;
};
inline AimWatch& TheAimWatch() {
    static AimWatch w;
    return w;
}

// The released word's bits as the read builds them (coop_player_input.h, Frame): pressed/held bit i is controller bit
// kPressedBits[i], released bit j controller bit kReleasedBits[j]. A given held bit that lets go gets the released bit
// of the same controller bit (none for a held bit with no released bit). By the read's layout only: no bit is named.
inline constexpr std::array<std::uint8_t, 14> kPressedBits{0, 1, 3, 4, 13, 14, 2, 5, 16, 17, 18, 19, 7, 6};
inline constexpr std::array<std::uint8_t, 8> kReleasedBits{4, 13, 14, 5, 16, 17, 18, 19};
inline std::uint8_t ReleasedOf(std::uint16_t held_bits) {
    std::uint8_t out = 0;
    for (std::size_t j = 0; j < kReleasedBits.size(); ++j) {
        for (std::size_t i = 0; i < kPressedBits.size(); ++i) {
            if (kPressedBits[i] == kReleasedBits[j] && (held_bits & (1u << i)) != 0) {
                out |= static_cast<std::uint8_t>(1u << j);
            }
        }
    }
    return out;
}

// CONFIRMED EDGES for one player (design section 2, the ONE mechanism). Pure; the caller locks (Gates).
//   Heard: a frame of their input arrived (the network thread): its pressed edges wait aside, with the time.
//   Enter: their sampled AS command entered a command of an enabled family (the Planner): the edges that waited at
//     most kConfirmMs are confirmed, and so is an edge heard up to kConfirmMs after it (the two ride one channel, the
//     sample may come first). Each confirmed edge is given once.
//   Give: the copy's buttons read (a game thread): the confirmed edges as pressed (once), their held level while their
//     player holds it, released when they let go or their command leaves the family (Leave). Everything else: 0.
// An edge that no command confirms in kConfirmMs is dropped (counted): that use is their look donor's, as before.
class ConfirmGate {
public:
    static constexpr std::uint64_t kConfirmMs = 150;
    static constexpr std::size_t kMaxWaiting = 8;

    struct Counts {
        std::array<std::uint32_t, kUseCount> given{};  // edges given, by family
        std::uint32_t dropped = 0;                    // edges no family confirmed in kConfirmMs
    };

    // A scene change, a parked or new copy: nothing waits, nothing is held. With sender_too (they left) also
    // forgotten: that their words were seen.
    void Reset(bool sender_too = false) {
        waiting_.clear();
        use_ = Use::none;
        entered_ms_ = 0;
        entry_given_ = false;
        to_give_ = 0;
        held_ = 0;
        up_ = 0;
        let_go_ = 0;
        last_held_ = 0;
        if (sender_too) words_seen_ = false;
    }
    void Heard(const Frame& f, std::uint64_t now_ms) {
        if (f.pressed != 0 || f.held != 0 || f.released != 0) words_seen_ = true;
        Expire(now_ms);
        const auto up = static_cast<std::uint16_t>(last_held_ & ~f.held);
        last_held_ = f.held;
        if (f.pressed != 0) {
            up_ &= static_cast<std::uint16_t>(~f.pressed);  // pressed anew
            if (use_ != Use::none && !entry_given_ && now_ms - entered_ms_ <= kConfirmMs) {
                Confirm(f.pressed);  // their command came first (one press per entry: the use's own)
                entry_given_ = true;
            } else {
                if (waiting_.size() >= kMaxWaiting) {
                    counts_.dropped += static_cast<std::uint32_t>(std::popcount(waiting_.front().bits));
                    waiting_.pop_front();
                }
                waiting_.push_back({f.pressed, now_ms});
            }
        }
        std::uint16_t waiting = 0;
        for (const Waiting& w : waiting_) waiting |= w.bits;
        up_ |= static_cast<std::uint16_t>(up & (held_ | to_give_ | waiting));  // (a tap may end before its confirm)
    }
    // Returns the edges confirmed now (0: none waited: the use is their donor's).
    std::uint32_t Enter(Use use, std::uint64_t now_ms) {
        if (use == Use::none) {
            Leave();
            return 0;
        }
        // U4: a step of a chain (a swing into its charge, a jump attack into its landing swing) is made by the press
        // already given and still held: it gives nothing new (a press that waits is for an entry of its own family).
        // (only while that press is held: let go, the next swing is a new entry with a press of its own)
        const bool chain_step = use != use_ && Chained(use_, use) && held_ != 0;
        if (use != use_ && !chain_step) {
            let_go_ |= held_;  // another family: the old levels end (a chain keeps them: Chained)
            held_ = 0;
            to_give_ = 0;
        }
        use_ = use;
        entered_ms_ = now_ms;
        entry_given_ = false;
        Expire(now_ms);
        if (chain_step) {
            entry_given_ = true;
            return 0;
        }
        // One press per entry: the newest that waited (the one that started this command). Older ones did something
        // else or nothing in their game (a C item, a door): never given, counted dropped (a copy never uses them).
        std::uint16_t bits = 0;
        if (!waiting_.empty()) {
            bits = waiting_.back().bits;
            waiting_.pop_back();
            for (const Waiting& w : waiting_) counts_.dropped += static_cast<std::uint32_t>(std::popcount(w.bits));
            waiting_.clear();
        }
        if (bits != 0) {
            Confirm(bits);
            entry_given_ = true;
        }
        return static_cast<std::uint32_t>(std::popcount(bits));
    }
    // Their command left the family: its held levels are released at the next read, nothing more is given.
    void Leave() {
        use_ = Use::none;
        entered_ms_ = 0;
        entry_given_ = false;
        to_give_ = 0;
        let_go_ |= held_;
        held_ = 0;
        up_ = 0;
    }
    Frame Give(const Frame& raw, std::uint64_t now_ms) {
        Expire(now_ms);
        Frame out = CoopPlayerInput::MovementOnly(raw);
        const std::uint16_t fresh = to_give_;
        to_give_ = 0;
        held_ |= fresh;
        const auto off = static_cast<std::uint16_t>((held_ & up_ & ~fresh) | let_go_);
        held_ &= static_cast<std::uint16_t>(~off);
        up_ &= static_cast<std::uint16_t>(~off);
        let_go_ = 0;
        out.pressed = fresh;
        out.held = held_;
        out.released = ReleasedOf(off);
        return out;
    }
    bool WordsSeen() const { return words_seen_; }
    Use Current() const { return use_; }
    bool HasWaiting() const { return !waiting_.empty(); }
    std::uint64_t GivenMs() const { return given_ms_; }
    Counts TakeCounts() { return std::exchange(counts_, Counts{}); }

private:
    struct Waiting {
        std::uint16_t bits;
        std::uint64_t ms;
    };
    void Expire(std::uint64_t now_ms) {
        while (!waiting_.empty() && now_ms - waiting_.front().ms > kConfirmMs) {
            counts_.dropped += static_cast<std::uint32_t>(std::popcount(waiting_.front().bits));
            waiting_.pop_front();
        }
    }
    void Confirm(std::uint16_t bits) {
        to_give_ |= bits;
        given_ms_ = std::max<std::uint64_t>(entered_ms_, 1);
        counts_.given[static_cast<std::size_t>(use_)] += static_cast<std::uint32_t>(std::popcount(bits));
    }
    std::deque<Waiting> waiting_;
    Use use_ = Use::none;
    std::uint64_t entered_ms_ = 0;
    bool entry_given_ = false;     // this entry gave its one press (another press waits for the next entry)
    std::uint64_t given_ms_ = 0;   // when the last edge was confirmed (the entry's time)
    std::uint16_t to_give_ = 0;    // confirmed, not given yet
    std::uint16_t held_ = 0;       // given and held
    std::uint16_t up_ = 0;         // of those, let go by their player (Heard)
    std::uint16_t let_go_ = 0;     // released at the next read (Leave, another family)
    std::uint16_t last_held_ = 0;  // their held word in the last frame heard
    bool words_seen_ = false;      // an older sender sends none: every use stays their donor's
    Counts counts_;
};

// One gate per player number (1..kMaxPlayers), shared by the network thread (Heard), the Planner (Enter, Leave, Of)
// and the game's pad read (Give). Any thread.
class Gates {
public:
    static constexpr std::size_t kMaxPlayers = CoopPlayerInput::Wraps::kMaxPlayers;
    struct State {
        bool words_seen = false;
        bool waiting = false;
        Use current = Use::none;
        std::uint64_t given_ms = 0;
    };
    void Heard(std::uint8_t n, const std::vector<Frame>& frames, std::uint64_t now_ms) {
        if (!Valid(n)) return;
        std::lock_guard lock(mutex_);
        for (const Frame& f : frames) gates_[n].Heard(f, now_ms);
    }
    std::uint32_t Enter(std::uint8_t n, Use use, std::uint64_t now_ms) {
        if (!Valid(n)) return 0;
        std::lock_guard lock(mutex_);
        return gates_[n].Enter(use, now_ms);
    }
    void Leave(std::uint8_t n) {
        if (!Valid(n)) return;
        std::lock_guard lock(mutex_);
        gates_[n].Leave();
    }
    Frame Give(std::uint8_t n, const Frame& raw, std::uint64_t now_ms) {
        if (!Valid(n)) return CoopPlayerInput::MovementOnly(raw);
        std::lock_guard lock(mutex_);
        return gates_[n].Give(raw, now_ms);
    }
    void Reset(std::uint8_t n, bool sender_too = false) {
        if (!Valid(n)) return;
        std::lock_guard lock(mutex_);
        gates_[n].Reset(sender_too);
    }
    void ResetAll() {
        std::lock_guard lock(mutex_);
        for (auto& g : gates_) g.Reset(true);
    }
    State Of(std::uint8_t n) const {
        if (!Valid(n)) return {};
        std::lock_guard lock(mutex_);
        const ConfirmGate& g = gates_[n];
        return {g.WordsSeen(), g.HasWaiting(), g.Current(), g.GivenMs()};
    }
    ConfirmGate::Counts TakeCounts(std::uint8_t n) {
        if (!Valid(n)) return {};
        std::lock_guard lock(mutex_);
        return gates_[n].TakeCounts();
    }

private:
    static bool Valid(std::uint8_t n) { return n >= 1 && n <= kMaxPlayers; }
    mutable std::mutex mutex_;
    std::array<ConfirmGate, kMaxPlayers + 1> gates_{};
};
inline Gates& TheGates() {
    static Gates gates;
    return gates;
}

// The sending game. The present thread.
class Sender {
public:
    static constexpr std::size_t kMaxFrames = 24;  // a message: the last one's frames and the new ones, at most

    void Reset() {
        previous_.clear();
        fresh_.clear();
        next_ = 0;
    }
    // U1 (LiveUsesSwitch): the button words go too (never the camera stick). Off: the move stick only, as before.
    void SetWords(bool on) { words_ = on; }
    // The local Link's frames since the last call (Wraps::TakeLocal), in order.
    void Push(const std::vector<Frame>& frames) {
        for (const Frame& f : frames) {
            fresh_.push_back(words_ ? WithWords(f) : ForCopy(f));  // what a copy may get is all that is sent
            if (fresh_.size() > kMaxFrames) {
                fresh_.erase(fresh_.begin());  // (a stall: the oldest are given up)
            }
            ++next_;
        }
    }
    // The next message: the frames of the message before and the new ones; nothing when there is nothing new.
    std::optional<proto::PlayerInput> Make(const View& view) {
        if (fresh_.empty()) return std::nullopt;
        std::vector<Frame> frames = previous_;
        frames.insert(frames.end(), fresh_.begin(), fresh_.end());
        std::uint32_t first = next_ - static_cast<std::uint32_t>(frames.size());
        if (frames.size() > kMaxFrames) {
            const std::size_t drop = frames.size() - kMaxFrames;
            frames.erase(frames.begin(), frames.begin() + static_cast<std::ptrdiff_t>(drop));
            first += static_cast<std::uint32_t>(drop);
        }
        // One frame a run: the count of runs is the count of frames, under kMaxPlayerInputRuns.
        proto::PlayerInput m;
        m.player_number = proto::kPlayerSelf;
        m.sequence = first;
        m.view = view;
        m.frames.assign(1 + frames.size() * (1 + CoopPlayerInput::kFrameBytes), 0);
        m.frames[0] = static_cast<std::uint8_t>(frames.size());
        for (std::size_t i = 0; i < frames.size(); ++i) {
            std::uint8_t* at = m.frames.data() + 1 + i * (1 + CoopPlayerInput::kFrameBytes);
            at[0] = 1;
            CoopPlayerInput::Encode(frames[i], at + 1);
        }
        previous_ = fresh_;
        fresh_.clear();
        return m;
    }

private:
    std::vector<Frame> previous_;
    std::vector<Frame> fresh_;
    std::uint32_t next_ = 0;  // the sequence of the next frame pushed
    bool words_ = false;
};
static_assert(Sender::kMaxFrames <= proto::kMaxPlayerInputRuns);
static_assert(CoopPlayerInput::kFrameBytes == proto::kPlayerInputFrameBytes);

// One sender's frames as they come. The network thread (one per player; the caller keeps them apart).
class Receiver {
public:
    // A sequence this far behind what was given is a new start of the sender (a rejoin, a restarted game).
    static constexpr std::uint32_t kRestartGap = 600;

    void Reset() { have_ = false; }
    // U1 (LiveUsesSwitch): the button words are kept (for ConfirmGate; Wraps gives them only through it). Off: dropped
    // here, as before.
    void SetWords(bool on) { words_ = on; }
    // The frames of `m` not given yet, in order (the stick put into `ours`, the camera stick dropped). Nothing
    // for a message that is not a batch.
    std::vector<Frame> Accept(const proto::PlayerInput& m, const View& ours) {
        std::vector<Frame> out;
        const auto frames = CoopPlayerInput::DecodeBatch(m.frames.data(), m.frames.size());
        if (!frames || frames->empty()) return out;
        const std::uint32_t end = m.sequence + static_cast<std::uint32_t>(frames->size());
        std::size_t skip = 0;
        if (have_) {
            const std::int32_t from = static_cast<std::int32_t>(m.sequence - next_);  // > 0: frames were lost
            const std::int32_t to = static_cast<std::int32_t>(end - next_);
            if (to <= 0 && to > -static_cast<std::int32_t>(kRestartGap)) {
                return out;  // all given already (a repeat, or late)
            }
            if (from < 0 && to > 0) {
                skip = static_cast<std::size_t>(-from);  // the first ones were in the message before
            }
        }
        for (std::size_t i = skip; i < frames->size(); ++i) {
            Frame f = words_ ? WithWords((*frames)[i]) : ForCopy((*frames)[i]);
            Restick(f, m.view, ours);
            out.push_back(f);
        }
        next_ = end;
        have_ = true;
        return out;
    }
    std::uint32_t Next() const { return next_; }

private:
    bool have_ = false;
    bool words_ = false;
    std::uint32_t next_ = 0;
};

}  // namespace CoopNativeInput
