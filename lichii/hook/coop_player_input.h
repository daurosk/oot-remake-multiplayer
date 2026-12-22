// SPDX-License-Identifier: GPL-3.0-or-later
// The other player's Link reads its own input (docs/native-player.md, step 2).
//
// The game's Player reads its pad in two small functions, each called from one
// AI node's update: the buttons (main+0x279ce80) and the sticks
// (main+0x279e2c0); a third (main+0x3025850) says whether input is off. On
// Hookshot all three are wrapped (patch 0017, wrap ids below). This file is
// what the wraps do, without any game or network code:
//   - for the local Link: after the game's own read, the bytes it read are
//     kept as one Frame for the other games;
//   - for another player's Link (a real Player actor, coop_native_player.h):
//     that player's next Frame is written where the game's read would have
//     put it, and the game's read is skipped.
// The Player code then runs on the same input in both games.
#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <utility>
#include <optional>
#include <vector>

namespace CoopPlayerInput {

// Wrap ids (hookshot/src/hos_coop_player.h, nx2/coop_player_wraps.py).
inline constexpr std::uint32_t kWrapButtons = 16;
inline constexpr std::uint32_t kWrapSticks = 17;
inline constexpr std::uint32_t kWrapInputOff = 18;
inline constexpr std::uint32_t kWrapControllerGet = 19;

// Rows 368/369: the Player's REAL pad read is main+0x574ab0, the Player component's input step (x19 = the component
// for the whole function, its actor at [x19+0x18]; getController("Player") and the input-off check are inlined
// there, so wraps 16-19 never run in this game). Patch 0017 r2 puts C after four of its instructions
// (nx2/coop_player_wraps.py PAD_SITES), each calling hos_coop_wrap(id, kPadPhase, registers):
inline constexpr std::uint32_t kPadButtons = 20;     // after main+0x574b9c: w10 pressed, w9 held, w8 released
inline constexpr std::uint32_t kPadSticks = 21;      // after main+0x574f78: s0/s1 the move stick, s12/s11 the other
inline constexpr std::uint32_t kPadOffButtons = 22;  // after main+0x574afc: x9 the input-off set (0 none)
inline constexpr std::uint32_t kPadOffSticks = 23;   // after main+0x574ee0: the same before the sticks' read
inline constexpr int kPadPhase = 2;                  // a site (C after an instruction), not a wrapped call
inline bool IsPadSite(std::uint32_t id) { return id >= kPadButtons && id <= kPadOffSticks; }

// Whether Hookshot's wrap mask (its world hello: one bit per wrap id) has the three a copy's input needs.
inline bool WrapsIn(std::uint64_t mask) {
    return ((mask >> kWrapButtons) & 1) != 0 && ((mask >> kWrapSticks) & 1) != 0 && ((mask >> kWrapInputOff) & 1) != 0;
}

// Whether the game has the wraps, as far as is known (rc3 smoke, 0.13.0: the module decided at its start, before
// Hookshot's world hello had given the mask, so every game read as "no wraps"). Not known until the hello's mask
// is set; Set returns true when the verdict changed (the caller logs it, once per change). Any thread.
class WrapsVerdict {
public:
    bool Set(bool present) {
        const int v = present ? 1 : 0;
        return state_.exchange(v, std::memory_order_acq_rel) != v;
    }
    bool Known() const { return state_.load(std::memory_order_acquire) >= 0; }
    bool Present() const { return state_.load(std::memory_order_acquire) == 1; }

private:
    std::atomic<int> state_{-1};  // -1 not known yet, 0 no, 1 yes
};

namespace addr {
// The buttons' out block (0x1d bytes, zeroed by the caller): the read (main+0x279ce80) ORs into it from the
// controller's three button words. The controller's words (its update, main+0x3483680 and main+0x36a228:
// hold at +0x114 is set, then +8 = hold & ~previous, +0xc = previous & ~hold, stored with one stp):
// +8 the buttons pressed this frame, +0xc those released this frame, +0x114 those held.
inline constexpr std::uint64_t kOutPressed = 0x18;   // u16: from the controller's +0x8 word (pressed this frame)
inline constexpr std::uint64_t kOutHeld = 0x1a;      // u16: from its +0x114 word (held)
inline constexpr std::uint64_t kOutReleased = 0x1c;  // u8: from its +0xc word (released this frame)
// The sticks' out block: +0 the controller's +0x120 pair (the move stick), +8 its +0x128 pair.
inline constexpr std::uint64_t kOutSticks = 0x0;
// An AI node's actor: [[[node+8]+8]+0x1f0] (main+0x973030).
inline constexpr std::uint64_t kNodeOwner = 0x8;
inline constexpr std::uint64_t kOwnerHolder = 0x8;
inline constexpr std::uint64_t kHolderActor = 0x1f0;
// Where the input-off check returns to in the buttons' node (main+0x279cdf4 is its call).
inline constexpr std::uint64_t kButtonsOffReturn = 0x279cdf8;
// getController's answer to a blocked asker (main+0x3b25f1c..0x3b25f28): the manager's two controllers with no
// device. +0xd0 when the real pad's vfunc+0x20 says it is in use (the normal case), +0xd8 otherwise.
inline constexpr std::uint64_t kStillController = 0xd0;
inline constexpr std::uint64_t kStillControllerOff = 0xd8;
// A controller's input words (as kOut* above): pressed +0x8, released +0xc, held +0x114, sticks +0x120 and +0x128.
inline constexpr std::uint64_t kPadPressed = 0x8;
inline constexpr std::uint64_t kPadReleased = 0xc;
inline constexpr std::uint64_t kPadHeld = 0x114;
inline constexpr std::uint64_t kPadSticks = 0x120;
// The pad read's component (x19 at the pad sites) keeps its actor at +0x18 (main+0x4b71c4: [[comp+0x18]+0x270]+0x358
// is the component again).
inline constexpr std::uint64_t kComponentActor = 0x18;
// The guest registers at a pad site: Hookshot's GuestContext (a64-kit rt/a64.h): x[32], pc, n z c v (one byte each),
// int halted, then vreg[32][2] (Q0-Q31 as two 64-bit halves) at byte 0x110.
inline constexpr std::size_t kCtxVregs = 0x110;
}  // namespace addr

// The vector registers of a pad site (Q0-Q31, two 64-bit halves each).
using Vregs = std::uint64_t (*)[2];
inline float SReg(const std::uint64_t (*v)[2], int n) {
    float f;
    const auto bits = static_cast<std::uint32_t>(v[n][0]);
    std::memcpy(&f, &bits, 4);
    return f;
}
inline void SetSReg(Vregs v, int n, float f) {  // as `ldr sN` writes it: the rest of the register 0
    std::uint32_t bits;
    std::memcpy(&bits, &f, 4);
    v[n][0] = bits;
    v[n][1] = 0;
}

// One game frame of a Player's input, as the two reads give it.
struct Frame {
    std::uint16_t pressed = 0;   // true for one frame: must reach the other game exactly once
    std::uint16_t held = 0;      // the level part: stays while nothing new comes
    std::uint8_t released = 0;   // as pressed
    std::array<float, 4> sticks{};  // move stick x, y; the other stick x, y

    bool operator==(const Frame& o) const {
        return pressed == o.pressed && held == o.held && released == o.released && sticks == o.sticks;
    }
    bool Level() const { return pressed == 0 && released == 0; }  // nothing that lasts one frame
};

// The out block's bits, as the read builds them (main+0x279cee4..0x279cf68, one tbnz + orr per bit): out bit i
// of pressed <- controller bit {0, 1, 3, 4, 13, 14, 2, 5, 16, 17, 18, 19, 7, 6}[i]; held the same for bits 0-11;
// released bit i <- controller bit {4, 13, 14, 5, 16, 17, 18, 19}[i]. Which pad button each controller bit is
// is NOT proven in a game, so no button is trusted by name (MovementOnly).

// Row 11: what another player's real Player may be given here. Only its move stick: no button at all (pressed,
// held and released all 0) and never the camera stick. A button could open a door, start a talk, play the
// Ocarina or use an item from THIS game's save in the viewer's game; the bits' meaning is not proven, so none is
// let through. Moving, running and the game's own jumps off ledges come from the stick alone.
inline Frame MovementOnly(Frame f) {
    f.pressed = 0;
    f.held = 0;
    f.released = 0;
    f.sticks[2] = 0.0f;
    f.sticks[3] = 0.0f;
    return f;
}

// The move stick is read against the camera: the other player pushed it
// against THEIR camera. Turned by (their camera yaw - ours), the local game
// gets the same direction in the world. Radians, counter-clockwise.
inline void TurnMoveStick(Frame& f, float radians) {
    const float c = std::cos(radians), s = std::sin(radians);
    const float x = f.sticks[0], y = f.sticks[1];
    f.sticks[0] = x * c - y * s;
    f.sticks[1] = x * s + y * c;
}

// On the wire: 21 bytes a frame, little endian. A run of the same level frame
// is one frame and a count.
inline constexpr std::size_t kFrameBytes = 21;

inline void Encode(const Frame& f, std::uint8_t* out) {
    std::memcpy(out + 0, &f.pressed, 2);
    std::memcpy(out + 2, &f.held, 2);
    out[4] = f.released;
    std::memcpy(out + 5, f.sticks.data(), 16);
}

inline Frame Decode(const std::uint8_t* in) {
    Frame f;
    std::memcpy(&f.pressed, in + 0, 2);
    std::memcpy(&f.held, in + 2, 2);
    f.released = in[4];
    std::memcpy(f.sticks.data(), in + 5, 16);
    for (float& v : f.sticks) {
        if (!std::isfinite(v)) v = 0.0f;       // never a NaN into the game
        v = std::fmax(-1.0f, std::fmin(1.0f, v));
    }
    return f;
}

// A batch: [u8 count] then count x ([u8 repeat][frame]); repeat = how many
// game frames in a row had this frame (1..255).
inline std::vector<std::uint8_t> EncodeBatch(const std::vector<Frame>& frames) {
    std::vector<std::uint8_t> out(1, 0);
    std::size_t i = 0;
    while (i < frames.size() && out[0] < 255) {
        std::size_t run = 1;
        while (frames[i].Level() && i + run < frames.size() && run < 255 && frames[i + run] == frames[i]) {
            ++run;
        }
        const std::size_t at = out.size();
        out.resize(at + 1 + kFrameBytes);
        out[at] = static_cast<std::uint8_t>(run);
        Encode(frames[i], out.data() + at + 1);
        ++out[0];
        i += run;
    }
    return out;
}

// std::nullopt: not a batch (too short, a run of 0).
inline std::optional<std::vector<Frame>> DecodeBatch(const std::uint8_t* in, std::size_t size) {
    if (size < 1 || size != 1 + std::size_t{in[0]} * (1 + kFrameBytes)) {
        return std::nullopt;
    }
    std::vector<Frame> frames;
    for (std::size_t n = 0; n < in[0]; ++n) {
        const std::uint8_t* at = in + 1 + n * (1 + kFrameBytes);
        if (at[0] == 0) {
            return std::nullopt;
        }
        frames.insert(frames.end(), at[0], Decode(at + 1));
    }
    return frames;
}

// One remote player's frames, from the network thread to the game thread that
// runs that player's Link. The two games do not run at the same rate: with
// nothing waiting the last frame's level part is given again (what is held
// stays held, nothing is pressed anew); with too many waiting two frames
// become one (edges kept), so the Link never lags further than kMaxWaiting.
class Queue {
public:
    static constexpr std::size_t kMaxWaiting = 4;

    void Push(const Frame& f) {
        std::lock_guard lock(mutex_);
        frames_.push_back(f);
        while (frames_.size() > kMaxWaiting) {
            Frame a = frames_.front();
            frames_.pop_front();
            Frame& b = frames_.front();  // the newer one keeps its level part
            b.pressed |= a.pressed;
            b.released |= a.released;
            ++merged_;
        }
    }
    // The frame for this game frame of the Link (called once a frame, at the buttons' read).
    Frame Next() {
        std::lock_guard lock(mutex_);
        if (!frames_.empty()) {
            current_ = frames_.front();
            frames_.pop_front();
        } else {
            current_.pressed = 0;
            current_.released = 0;
            ++repeated_;
        }
        return current_;
    }
    Frame Current() const {  // the frame Next() gave last (the sticks' read of the same game frame)
        std::lock_guard lock(mutex_);
        return current_;
    }
    void Clear() {
        std::lock_guard lock(mutex_);
        frames_.clear();
        current_ = Frame{};
    }
    std::size_t Waiting() const {
        std::lock_guard lock(mutex_);
        return frames_.size();
    }
    std::uint64_t merged() const { return merged_.load(std::memory_order_relaxed); }
    std::uint64_t repeated() const { return repeated_.load(std::memory_order_relaxed); }

private:
    mutable std::mutex mutex_;
    std::deque<Frame> frames_;
    Frame current_;
    std::atomic<std::uint64_t> merged_{0};
    std::atomic<std::uint64_t> repeated_{0};
};

// Guest memory for the wraps.
struct Guest {
    std::function<bool(std::uint64_t, void*, std::size_t)> read;
    std::function<bool(std::uint64_t, const void*, std::size_t)> write;
};

// What the three wraps do. One object for the game; any game thread.
class Wraps {
public:
    static constexpr std::size_t kMaxPlayers = 16;  // player numbers 1..16

    void SetMainBase(std::uint64_t main_base) { main_base_ = main_base; }  // before the first wrap
    // Which actor is player `number`'s Link here (0: none). The calc thread.
    void SetRemote(std::uint8_t number, std::uint64_t actor) {
        if (number >= 1 && number <= kMaxPlayers) {
            if (actors_[number].exchange(actor, std::memory_order_relaxed) != actor) {
                queues_[number].Clear();
            }
        }
    }
    // Row 11 animations: player `number`'s Link is parked out of sight (their puppet shows what they do): it is
    // given no input (a still pad) and their frames meanwhile are dropped, so it never walks off under the floor
    // and does not replay them when shown again. The calc thread.
    void SetParked(std::uint8_t number, bool parked) {
        if (number >= 1 && number <= kMaxPlayers) parked_[number].store(parked, std::memory_order_relaxed);
    }
    // Row 11 first run: other players' real Players in the game that are no player's Link here now (a stray still
    // being deleted): a still pad, and their reads are never the local Link's frames. Unknown actors otherwise
    // get the game's own read (the local Link). Up to kMaxStill; the calc thread.
    void SetStill(const std::vector<std::uint64_t>& actors) {
        std::size_t i = 0;
        for (; i < actors.size() && i < kMaxStill; ++i) still_[i].store(actors[i], std::memory_order_relaxed);
        for (; i < kMaxStill; ++i) still_[i].store(0, std::memory_order_relaxed);
    }
    // design-native-copies-uses-0144 U1: the ONE place a copy may get a button (CoopNativeInput::ConfirmGate, set by
    // the glue while LICHII_COOP_LIVE_USES is on): given a player number and the frame its queue gives, the words that
    // player's own game confirmed. Unset (the default, the switch off): no button, as before. Any thread.
    using GiveFn = Frame (*)(std::uint8_t number, const Frame& raw);
    void SetGive(GiveFn give) { give_.store(give, std::memory_order_release); }
    // That player's frames, from the network thread. The only way into a copy's queue, so MovementOnly here is
    // the last guard (B #187): whatever a caller passes, no button and no camera stick ever reaches a copy. With a
    // GiveFn set (U1) the words wait in the queue, and every read of them passes it (CopyButtons); never the camera
    // stick.
    void Receive(std::uint8_t number, const std::vector<Frame>& frames, float turn_radians = 0.0f) {
        if (number < 1 || number > kMaxPlayers) return;
        const bool words = give_.load(std::memory_order_acquire) != nullptr;
        for (Frame f : frames) {
            if (words) {
                f.sticks[2] = 0.0f;
                f.sticks[3] = 0.0f;
            } else {
                f = MovementOnly(f);
            }
            if (turn_radians != 0.0f) TurnMoveStick(f, turn_radians);
            queues_[number].Push(f);
        }
    }
    // The local Link's frames since the last call, for the network.
    std::vector<Frame> TakeLocal() {
        std::lock_guard lock(local_mutex_);
        std::vector<Frame> out;
        out.swap(local_);
        return out;
    }
    const Queue& QueueOf(std::uint8_t number) const { return queues_[number]; }

    // The module's hos_coop_wrap for ids 16-18: `x` the guest registers (x[19]
    // the caller's node, x[0] the out block at phase 0). Returns 1 when the
    // game's function must not run (phase 0 only).
    int Wrap(std::uint32_t id, int phase, std::uint64_t* x, const Guest& guest) {
        if (id >= kWrapButtons && id <= kWrapControllerGet && phase == 0) {
            by_id_[id - kWrapButtons].fetch_add(1, std::memory_order_relaxed);
        }
        if (id == kWrapControllerGet) {
            return ControllerGet(phase, x, guest);
        }
        if (id != kWrapButtons && id != kWrapSticks && id != kWrapInputOff) {
            return 0;
        }
        const std::uint64_t actor = ActorOf(x[19], guest);
        const int remote = actor != 0 ? RemoteOf(actor) : 0;
        const bool still = remote == 0 && IsStill(actor);
        if (phase == 0) {
            if (id != kWrapInputOff) Out(id) = x[0];
            if (still) {
                if (id == kWrapInputOff) return 0;  // (its own menu/event rule: it gets nothing either way)
                const Frame f{};
                if (id == kWrapButtons) {
                    guest.write(x[0] + addr::kOutPressed, &f.pressed, 2);
                    guest.write(x[0] + addr::kOutHeld, &f.held, 2);
                    guest.write(x[0] + addr::kOutReleased, &f.released, 1);
                } else {
                    guest.write(x[0] + addr::kOutSticks, f.sticks.data(), 16);
                }
                return 1;
            }
            if (remote == 0) {
                return 0;  // the local Link (or not known): the game's own read
            }
            Queue& q = queues_[static_cast<std::size_t>(remote)];
            if (parked_[static_cast<std::size_t>(remote)].load(std::memory_order_relaxed) && id != kWrapInputOff) {
                q.Clear();  // (parked: a still pad)
                const Frame f{};
                if (id == kWrapButtons) {
                    guest.write(x[0] + addr::kOutPressed, &f.pressed, 2);
                    guest.write(x[0] + addr::kOutHeld, &f.held, 2);
                    guest.write(x[0] + addr::kOutReleased, &f.released, 1);
                } else {
                    guest.write(x[0] + addr::kOutSticks, f.sticks.data(), 16);
                }
                return 1;
            }
            if (id == kWrapInputOff) {
                x[0] = 0;  // the local game's menu or event does not stop another player's Link
            } else if (id == kWrapButtons) {
                const Frame f = CopyButtons(static_cast<std::uint8_t>(remote), q.Next());
                guest.write(x[0] + addr::kOutPressed, &f.pressed, 2);
                guest.write(x[0] + addr::kOutHeld, &f.held, 2);
                guest.write(x[0] + addr::kOutReleased, &f.released, 1);
            } else {
                const Frame f = MovementOnly(q.Current());
                guest.write(x[0] + addr::kOutSticks, f.sticks.data(), 16);
            }
            return 1;
        }
        if (remote != 0 || actor == 0 || still) {
            return 0;
        }
        // Phase 1, the local Link: keep what the game read.
        if (id == kWrapInputOff) {
            // Input off (a menu, an event): the node skips its read, the Link gets nothing, and so
            // do its copies. Both nodes ask; the buttons' node (by its return address) makes the frame.
            if ((x[0] & 1) != 0) {
                {
                    std::lock_guard lock(local_mutex_);
                    local_sticks_ = {};
                }
                if (main_base_ != 0 && x[30] == main_base_ + addr::kButtonsOffReturn) {
                    Local(Frame{});
                }
            }
            return 0;
        }
        std::uint64_t& out = Out(id);
        if (out == 0) {
            return 0;  // a phase 1 without its phase 0 (the module was loaded in between)
        }
        if (id == kWrapSticks) {
            std::array<float, 4> sticks{};
            if (guest.read(out + addr::kOutSticks, sticks.data(), 16)) {
                std::lock_guard lock(local_mutex_);
                local_sticks_ = sticks;
            }
        } else {
            Frame f;
            if (guest.read(out + addr::kOutPressed, &f.pressed, 2) && guest.read(out + addr::kOutHeld, &f.held, 2) &&
                guest.read(out + addr::kOutReleased, &f.released, 1)) {
                Local(f);
            }
        }
        out = 0;
        return 0;
    }

    // Our Link's actor here (0: not known yet). The calc thread, each frame.
    void SetLocal(std::uint64_t actor) { ours_actor_.store(actor, std::memory_order_relaxed); }
    // With no session (Leave, a stop for a code mod): the last session's Link must not stay "ours", or every later one
    // (a save load, an age change) is unknown and reads nothing. `link`: the game's own Link now (0: none), kept only
    // while copies of the session are still in the game (an unlisted one stays unknown, never our pad); then 0, as in
    // a game that never had a session. The calc thread.
    void SetLocalSolo(bool copies_left, std::uint64_t link) { SetLocal(copies_left ? link : 0); }
    // Local co-op: the controller index (1-3) an extra local player's Player reads, 0 for any other actor. Set once,
    // any time (the sites read it on the game's threads).
    using PadOfFn = int (*)(std::uint64_t actor);
    void SetLocalPads(PadOfFn of) { local_pad_of_.store(of, std::memory_order_release); }

    // Who a pad site's Player is.
    enum class Who { ours, remote, still, local_pad, unknown };
    Who WhoIs(std::uint64_t actor, int* remote = nullptr, int* pad = nullptr) const {
        const int r = actor != 0 ? RemoteOf(actor) : 0;
        if (remote) *remote = r;
        if (r != 0) {
            return parked_[static_cast<std::size_t>(r)].load(std::memory_order_relaxed) ? Who::still : Who::remote;
        }
        if (IsStill(actor)) return Who::still;
        const std::uint64_t ours = ours_actor_.load(std::memory_order_relaxed);
        if (actor == 0) return Who::unknown;
        if (actor == ours) return Who::ours;
        // Before "our Link not known yet": with no session nothing sets it (split screen solo), and an extra local
        // player reads its own controller there too, never player 1's.
        if (const PadOfFn of = local_pad_of_.load(std::memory_order_acquire)) {
            if (const int k = of(actor); k > 0) {
                if (pad) *pad = k;
                return Who::local_pad;
            }
        }
        if (ours == 0) return Who::ours;  // (our Link not known: the only Player left is the game's own)
        return Who::unknown;  // another Player that is neither ours nor a known copy: never our pad
    }

    // Rows 368/369: a pad site of the Player's real pad read (patch 0017 r2, ids kPadButtons..kPadOffSticks). x the
    // guest registers, v the vector registers. Our Link: what the game read is kept for the others (the buttons at
    // 20, the frame made at 21, the same read). Another player's Link: that player's move stick, never a button and
    // never our pad; parked, still and unknown Players: nothing at all (a still pad); an extra local co-op player's:
    // its own controller (controller(k): its words, or 0 when the game has none). At 22/23 every Player but ours
    // reads as if the local game's input-off set were empty (a menu or event of ours does not stop it). Returns 0.
    int PadSite(std::uint32_t id, std::uint64_t* x, Vregs v, const Guest& guest,
                const std::function<std::uint64_t(int)>& controller = {}) {
        if (!IsPadSite(id) || x == nullptr || v == nullptr) return 0;
        pad_calls_[id - kPadButtons].fetch_add(1, std::memory_order_relaxed);
        std::uint64_t actor = 0;
        if (x[19] == 0 || !guest.read(x[19] + addr::kComponentActor, &actor, 8)) actor = 0;
        int remote = 0, pad = 0;
        const Who who = WhoIs(actor, &remote, &pad);
        if (who == Who::ours) {
            ours_seen_.fetch_add(1, std::memory_order_relaxed);
            if (id == kPadButtons) {
                Pending() = {static_cast<std::uint16_t>(x[10]), static_cast<std::uint16_t>(x[9]),
                             static_cast<std::uint8_t>(x[8]), {}};
            } else if (id == kPadSticks) {
                Frame f = std::exchange(Pending(), Frame{});
                f.sticks = {SReg(v, 0), SReg(v, 1), SReg(v, 12), SReg(v, 11)};
                for (float& s : f.sticks) {
                    if (!std::isfinite(s)) s = 0.0f;
                }
                {
                    std::lock_guard lock(local_mutex_);
                    local_sticks_ = f.sticks;
                }
                Local(f);
                ours_frames_.fetch_add(1, std::memory_order_relaxed);
            }
            return 0;
        }
        if (who == Who::unknown && actor == 0) return 0;  // (no actor read: leave the game's values)
        copy_sites_[id - kPadButtons].fetch_add(1, std::memory_order_relaxed);
        if (id == kPadOffButtons || id == kPadOffSticks) {
            x[9] = 0;  // not stopped by our menus or events: it reads (what the sites below give it)
            return 0;
        }
        Frame f{};
        if (who == Who::still && remote != 0 && id == kPadButtons) {
            queues_[static_cast<std::size_t>(remote)].Clear();  // (parked: its frames meanwhile are dropped)
        }
        if (who == Who::remote) {
            Queue& q = queues_[static_cast<std::size_t>(remote)];
            f = id == kPadButtons ? CopyButtons(static_cast<std::uint8_t>(remote), q.Next()) : MovementOnly(q.Current());
        } else if (who == Who::local_pad) {
            const std::uint64_t c = controller ? controller(pad) : 0;
            std::uint32_t words[2] = {0, 0}, held = 0;
            float sticks[4] = {0, 0, 0, 0};
            if (c != 0 && guest.read(c + addr::kPadPressed, words, 8) && guest.read(c + addr::kPadHeld, &held, 4) &&
                guest.read(c + addr::kPadSticks, sticks, 16)) {
                if (id == kPadButtons) {
                    x[10] = words[0], x[9] = held, x[8] = words[1];
                } else {
                    SetSReg(v, 0, sticks[0]), SetSReg(v, 1, sticks[1]), SetSReg(v, 12, sticks[2]),
                        SetSReg(v, 11, sticks[3]);
                }
                return 0;
            }
        }
        if (id == kPadButtons) {
            // MovementOnly: never a button, but what the gate gave a remote copy (U1, CopyButtons; 0 otherwise).
            x[10] = f.pressed, x[9] = f.held, x[8] = f.released;
        } else {
            SetSReg(v, 0, f.sticks[0]);
            SetSReg(v, 1, f.sticks[1]);
            SetSReg(v, 12, 0.0f);  // never the camera stick
            SetSReg(v, 11, 0.0f);
            if (who == Who::remote && (f.sticks[0] != 0.0f || f.sticks[1] != 0.0f)) {
                remote_moves_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        return 0;
    }

    // The pad sites seen (any thread): per id 20..23 every call, and those for another Player than ours.
    struct PadCounts {
        std::array<std::uint64_t, 4> calls{}, copies{};
        std::uint64_t ours = 0;          // sites of our own Link
        std::uint64_t remote_moves = 0;  // sticks given to a copy that were not 0 (its player's move stick)
    };
    PadCounts Pads() const {
        PadCounts c;
        for (std::size_t i = 0; i < 4; ++i) {
            c.calls[i] = pad_calls_[i].load(std::memory_order_relaxed);
            c.copies[i] = copy_sites_[i].load(std::memory_order_relaxed);
        }
        c.ours = ours_seen_.load(std::memory_order_relaxed);
        c.remote_moves = remote_moves_.load(std::memory_order_relaxed);
        return c;
    }
    // Whether this game has the real pad read's sites (our Link ran through them): only then can a copy be given
    // its player's input and never ours.
    bool PadSeen() const { return ours_seen_.load(std::memory_order_relaxed) != 0; }
    // Each look of the module's frame (one thread, `now_ms` a steady clock): when our Link's read made no frame for
    // kStopMs (a menu or an event of ours took its input: the read stops before the sites), one still frame goes
    // out, so the others' copy of our Link stops instead of walking on with the last stick held. By time, not by
    // looks: the module's frame may run more often than the game's. Returns true when it sent one.
    static constexpr std::uint64_t kStopMs = 150;
    bool Tick(std::uint64_t now_ms) {
        const std::uint64_t made = ours_frames_.load(std::memory_order_relaxed);
        if (made != last_made_ || last_ms_ == 0) {
            last_made_ = made;
            last_ms_ = now_ms;
            stopped_ = false;
            return false;
        }
        if (!PadSeen() || stopped_ || now_ms - last_ms_ < kStopMs) return false;
        stopped_ = true;
        {
            std::lock_guard lock(local_mutex_);
            local_sticks_ = {};
        }
        Local(Frame{});
        return true;
    }

    // Rows 368/369: what wrap 19 did, for the log and the proof (any thread).
    struct AskCounts {
        std::uint64_t copy_asks = 0;     // a copy's node asked: given the game's still controller
        std::uint64_t no_still = 0;      // a copy's node asked, but the manager had no still controller (Fail)
        std::uint64_t other_asks = 0;    // every other ask (our Link, menus, the Ocarina): the game's own answer
        std::uint64_t last_copy_caller = 0;  // main offset of the last copy ask's caller (x30 - main), 0 none
        std::uint64_t still = 0;         // the still controller last given
        std::uint64_t not_still = 0;     // asks whose still controller had a word or stick set (Fail)
    };
    AskCounts Asks() const {
        AskCounts c;
        c.copy_asks = copy_asks_.load(std::memory_order_relaxed);
        c.no_still = no_still_.load(std::memory_order_relaxed);
        c.other_asks = other_asks_.load(std::memory_order_relaxed);
        c.last_copy_caller = last_copy_caller_.load(std::memory_order_relaxed);
        c.still = still_given_.load(std::memory_order_relaxed);
        c.not_still = not_still_.load(std::memory_order_relaxed);
        return c;
    }

    static std::uint64_t ActorOf(std::uint64_t node, const Guest& guest) {
        std::uint64_t owner = 0, holder = 0, actor = 0;
        if (node == 0 || !guest.read(node + addr::kNodeOwner, &owner, 8) || owner == 0 ||
            !guest.read(owner + addr::kOwnerHolder, &holder, 8) || holder == 0 ||
            !guest.read(holder + addr::kHolderActor, &actor, 8)) {
            return 0;
        }
        return actor;
    }

private:
    // U1: the buttons a copy's read gets of `raw` (its queue's frame): the GiveFn's (ConfirmGate), else none.
    Frame CopyButtons(std::uint8_t number, const Frame& raw) const {
        const GiveFn give = give_.load(std::memory_order_acquire);
        Frame f = give != nullptr ? give(number, raw) : MovementOnly(raw);
        f.sticks[2] = 0.0f;
        f.sticks[3] = 0.0f;
        return f;
    }
    // Wrap 19, getController(manager x0, index w1, asker's hash w2) at main+0x3b25e00 (rows 368/369). It has 19
    // callers; only the two reads above (16, 17) are a copy's own wrapped reads, and those skip the controller for a
    // copy. The other 17 (main+0x17bd74, 0x268d104, 0x27d2030, 0x28823e4, ... 0x3bb9aa0; most are AI node updates
    // that keep their node in x19, e.g. main+0x2882380 reads the move stick at controller+0x120) asked controller 0
    // for whoever ran them, so a copy's nodes read OUR pad: it walked with our Link and fired its slingshot from our
    // buttons (owner rc15). At phase 0 x19 is still the caller's (getController saves it at +0x10 and restores it),
    // so its node gives the asker's actor. A copy's ask (or a stray's) gets what the game itself gives a blocked asker
    // (main+0x3b25f08..0x3b25f28: manager+0xd0 when the real pad says it is in use, its vfunc+0x20, the normal case;
    // else +0xd8): one of two controllers the manager makes with no device (main+0x3b24604, 0x3b246c8), so its words
    // and sticks stay 0. Every other ask gets the game's own answer.
    int ControllerGet(int phase, std::uint64_t* x, const Guest& guest) {
        thread_local std::uint64_t manager = 0;  // phase 0 -> 1 of this thread's ask (0: not a copy's)
        calls_[phase == 0 ? 0 : 1].fetch_add(1, std::memory_order_relaxed);
        if (phase == 0) {
            manager = 0;
            Probe(x, guest);
            const std::uint64_t actor = ActorOf(x[19], guest);
            if (actor != 0 && (RemoteOf(actor) != 0 || IsStill(actor))) {
                manager = x[0];
                if (main_base_ != 0 && x[30] > main_base_) {
                    last_copy_caller_.store(x[30] - main_base_, std::memory_order_relaxed);
                }
            } else {
                other_asks_.fetch_add(1, std::memory_order_relaxed);
            }
            return 0;
        }
        if (manager == 0) return 0;
        const std::uint64_t m = std::exchange(manager, 0);
        std::uint64_t still = 0;
        if (!guest.read(m + addr::kStillController, &still, 8) || still == 0) {
            guest.read(m + addr::kStillControllerOff, &still, 8);
        }
        if (still == 0) {
            no_still_.fetch_add(1, std::memory_order_relaxed);  // (Frame fails the session: no copy reads our pad)
            return 0;
        }
        x[0] = still;
        still_given_.store(still, std::memory_order_relaxed);
        copy_asks_.fetch_add(1, std::memory_order_relaxed);
        // The proof that it is still: its words and sticks are 0 (a press on our pad must never show here).
        std::uint32_t words[2] = {1, 1}, held = 1;
        std::array<float, 4> sticks{1.0f, 0.0f, 0.0f, 0.0f};
        if (!guest.read(still + addr::kPadPressed, words, 8) || !guest.read(still + addr::kPadHeld, &held, 4) ||
            !guest.read(still + addr::kPadSticks, sticks.data(), 16) || words[0] != 0 || words[1] != 0 || held != 0 ||
            sticks != std::array<float, 4>{}) {
            not_still_.fetch_add(1, std::memory_order_relaxed);  // (Frame fails the session)
        }
        return 0;
    }

public:
    // Rows 368/369 probe: per getController caller (x30 - main), how often it asked and, for any ask whose
    // registers x19..x28 point at a copy (the register itself, or its node chain), which register and how.
    struct CallerProbe {
        std::uint64_t caller = 0, asks = 0, x19 = 0, copy_hits = 0;
        int reg = -1;      // the register that pointed at a copy
        int how = -1;      // 0 the actor itself, 1 a node ([[[r+8]+8]+0x1f0])
    };
    std::array<std::uint64_t, 2> Calls() const {
        return {calls_[0].load(std::memory_order_relaxed), calls_[1].load(std::memory_order_relaxed)};
    }
    std::array<std::uint64_t, 4> ById() const {
        return {by_id_[0].load(), by_id_[1].load(), by_id_[2].load(), by_id_[3].load()};
    }
    std::vector<CallerProbe> Probes() const {
        std::lock_guard lock(probe_mutex_);
        return probes_;
    }

private:
    void Probe(const std::uint64_t* x, const Guest& guest) {
        const std::uint64_t caller = main_base_ != 0 && x[30] > main_base_ ? x[30] - main_base_ : x[30];
        int reg = -1, how = -1;
        bool any = false;
        for (std::size_t n = 1; n <= kMaxPlayers && !any; ++n) any = actors_[n].load(std::memory_order_relaxed) != 0;
        if (any) {
            for (int r = 19; r <= 28 && reg < 0; ++r) {
                if (RemoteOf(x[r]) != 0) {
                    reg = r, how = 0;
                } else if (const auto a = ActorOf(x[r], guest); a != 0 && RemoteOf(a) != 0) {
                    reg = r, how = 1;
                }
            }
        }
        std::lock_guard lock(probe_mutex_);
        for (auto& p : probes_) {
            if (p.caller != caller) continue;
            ++p.asks;
            p.x19 = x[19];
            if (reg >= 0) ++p.copy_hits, p.reg = reg, p.how = how;
            return;
        }
        if (probes_.size() < 40) probes_.push_back({caller, 1, x[19], reg >= 0 ? 1u : 0u, reg, how});
    }

    bool IsStill(std::uint64_t actor) const {
        if (actor == 0) return false;
        for (const auto& a : still_) {
            if (a.load(std::memory_order_relaxed) == actor) return true;
        }
        return false;
    }
    int RemoteOf(std::uint64_t actor) const {
        for (std::size_t n = 1; n <= kMaxPlayers; ++n) {
            if (actors_[n].load(std::memory_order_relaxed) == actor) return static_cast<int>(n);
        }
        return 0;
    }
    static std::uint64_t& Out(std::uint32_t id) {
        thread_local std::uint64_t out[2] = {0, 0};
        return out[id == kWrapSticks ? 1 : 0];
    }
    // One frame for each buttons' read (or input-off) of the local Link, with the newest sticks.
    void Local(Frame f) {
        std::lock_guard lock(local_mutex_);
        f.sticks = local_sticks_;
        if (local_.size() < kLocalMax) {
            local_.push_back(f);
        }
    }

    // The buttons site's values of our Link, until the sticks site of the same read makes the frame (this thread).
    static Frame& Pending() {
        thread_local Frame pending;
        return pending;
    }
    std::atomic<std::uint64_t> ours_actor_{0};
    std::atomic<PadOfFn> local_pad_of_{nullptr};
    std::atomic<GiveFn> give_{nullptr};  // U1 (SetGive)
    std::array<std::atomic<std::uint64_t>, 4> pad_calls_{};
    std::array<std::atomic<std::uint64_t>, 4> copy_sites_{};
    std::atomic<std::uint64_t> ours_seen_{0};
    std::atomic<std::uint64_t> remote_moves_{0};
    std::atomic<std::uint64_t> ours_frames_{0};
    std::uint64_t last_made_ = 0;  // (Tick, one thread)
    std::uint64_t last_ms_ = 0;
    bool stopped_ = false;

    static constexpr std::size_t kLocalMax = 512;  // nobody takes them (not connected): no growth
    std::array<std::atomic<std::uint64_t>, kMaxPlayers + 1> actors_{};
    std::array<std::atomic<bool>, kMaxPlayers + 1> parked_{};
    static constexpr std::size_t kMaxStill = 32;
    std::array<std::atomic<std::uint64_t>, kMaxStill> still_{};
    std::array<Queue, kMaxPlayers + 1> queues_;
    std::mutex local_mutex_;
    std::vector<Frame> local_;
    std::array<float, 4> local_sticks_{};
    std::uint64_t main_base_ = 0;
    std::atomic<std::uint64_t> copy_asks_{0};
    std::atomic<std::uint64_t> no_still_{0};
    std::atomic<std::uint64_t> other_asks_{0};
    std::atomic<std::uint64_t> last_copy_caller_{0};
    std::atomic<std::uint64_t> still_given_{0};
    std::atomic<std::uint64_t> not_still_{0};
    std::array<std::atomic<std::uint64_t>, 2> calls_{};
    std::array<std::atomic<std::uint64_t>, 4> by_id_{};
    mutable std::mutex probe_mutex_;
    std::vector<CallerProbe> probes_;
};

}  // namespace CoopPlayerInput
