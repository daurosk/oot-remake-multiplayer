// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// fix-boss-core-hookshot-0152: a boss or part the game's hookshot draws to Link (it has a Liftable: Morpha's core, Flare
// Dancer's), hooked by a player whose game does not run it. The hook moves the copy in the hooker's game, but the Mover
// put it back at its owner's place each frame, and the owner's own one never left its place. So, while our hook holds a
// copy, its place is our game's, and its owner's game is told it (DAMAGE hook_pull); when the hook lets go (hook_drop)
// the owner's game takes the hookshot's hit there, and its own AI makes the move the game has for it.
// Pure: no game memory, no names.

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace CoopHookPull {

using Vec3 = std::array<float, 3>;

// The Liftable (build e0f3ccfaf50065ae): actor +0x270 -> table +0x2c0 -> Liftable; u8 +0x28 valid, u32 +0x2c its state.
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kComponentLiftable = 0x2c0;
inline constexpr std::uint64_t kLiftableValid = 0x28;
inline constexpr std::uint64_t kLiftableState = 0x2c;
// Its states as the game's own queries test them: setup 1 (StateIsSetup), bound 2, 3, 4, 8 (QueryLiftableIsBindState,
// main+0x2a4a600, mask 0x11c), thrown 6, falling 7 (QueryLiftableIsFall, main+0x2a4a770), on the ground 0 and 10.
constexpr bool Bound(std::uint32_t state) { return state < 32 && ((0x11eu >> state) & 1u) != 0; }
constexpr bool InAir(std::uint32_t state) { return state == 6 || state == 7; }

inline constexpr std::uint64_t kSayEveryUs = 50'000;        // the copy's place, said this often while it is drawn
inline constexpr std::uint64_t kLongestUs = 4'000'000;      // no pull of the game's is longer: let go
inline constexpr std::uint64_t kGapUs = 300'000;            // not stepped for this long (a pause, a load): over
inline constexpr std::uint64_t kFollowWaitUs = 1'500'000;   // let go: its owner's place is waited for this long
inline constexpr float kFollowNearM = 1.5f;                 // ... or until it is this near ours
inline constexpr std::uint64_t kSilentUs = 500'000;         // owner: no word for this long: the hooker is gone
inline constexpr std::uint64_t kSettleUs = 100'000;         // owner: held at the last place until its AI's move starts
inline constexpr float kFarthestM = 60.0f;                  // owner: a place farther than this from its own is refused

inline float Apart(const Vec3& a, const Vec3& b) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

// The hooker's game: one copy, stepped each frame.
class Copy {
public:
    enum class Say : std::uint8_t { nothing, pull, drop };
    struct Out {
        bool keep = false;  // its place is our game's: no put this frame
        Say say = Say::nothing;
    };
    // `shooting`: our Link's main verb is the hookshot's (only our own hook starts a pull). `state`: its Liftable's
    // (nullopt: none, or not read). `ours` where our game has it, `owners` where its owner has it.
    Out Step(std::uint64_t now_us, bool shooting, std::optional<std::uint32_t> state, const Vec3& ours,
             const Vec3& owners) {
        if (phase_ != Phase::idle && (now_us < seen_at_ || now_us - seen_at_ > kGapUs)) {
            Reset();
        }
        seen_at_ = now_us;
        const bool bound = state && Bound(*state);
        if (phase_ != Phase::drawn && shooting && bound && !spent_) {
            phase_ = Phase::drawn;
            began_at_ = now_us;
            said_at_ = now_us;
            return {true, Say::pull};
        }
        if (!bound) {
            spent_ = false;
        }
        if (phase_ == Phase::drawn) {
            const bool late = now_us - began_at_ >= kLongestUs;
            if (!late && (bound || (state && InAir(*state)))) {
                if (now_us - said_at_ < kSayEveryUs) {
                    return {true, Say::nothing};
                }
                said_at_ = now_us;
                return {true, Say::pull};
            }
            spent_ = late && bound;  // (one bind, one pull)
            phase_ = Phase::follow;
            let_go_at_ = now_us;
            return {true, Say::drop};
        }
        if (phase_ == Phase::follow) {
            if (now_us - let_go_at_ < kFollowWaitUs && Apart(ours, owners) > kFollowNearM) {
                return {true, Say::nothing};
            }
            phase_ = Phase::idle;
        }
        return {};
    }
    bool Active(std::uint64_t now_us) const {
        return phase_ != Phase::idle && now_us >= seen_at_ && now_us - seen_at_ <= kGapUs;
    }
    // Our hook holds it now (not the wait for its owner's place after).
    bool Drawn(std::uint64_t now_us) const { return phase_ == Phase::drawn && Active(now_us); }
    void Reset() { *this = Copy{}; }

private:
    enum class Phase : std::uint8_t { idle, drawn, follow };
    Phase phase_ = Phase::idle;
    bool spent_ = false;
    std::uint64_t began_at_ = 0;
    std::uint64_t said_at_ = 0;
    std::uint64_t seen_at_ = 0;
    std::uint64_t let_go_at_ = 0;
};

// The owner's game: our real one, drawn by another player's hook.
class Owned {
public:
    // Their word. False: refused (a place that is none, too far, or another player's pull is on).
    bool Take(std::uint64_t now_us, std::uint8_t from, const Vec3& place, const Vec3& ours, bool drop) {
        for (const float v : place) {
            if (!std::isfinite(v)) {
                return false;
            }
        }
        if (Apart(place, ours) > kFarthestM || (from_ != 0 && from_ != from && Active(now_us))) {
            return false;
        }
        if (!Active(now_us)) {
            shown_.reset();
        }
        from_ = from;
        place_ = place;
        at_ = now_us;
        dropped_ = drop;
        return true;
    }
    // Where it goes this frame (nullopt: it is its own game's). Eased to a place said 20 times a second; at the end put
    // exactly there, where the hit is taken.
    std::optional<Vec3> Place(std::uint64_t now_us, const Vec3& ours) {
        if (!Active(now_us)) {
            Reset();
            return std::nullopt;
        }
        if (dropped_) {
            return place_;
        }
        Vec3 out = shown_.value_or(ours);
        for (std::size_t i = 0; i < 3; ++i) {
            out[i] += (place_[i] - out[i]) * 0.35f;
        }
        shown_ = out;
        return out;
    }
    bool Active(std::uint64_t now_us) const {
        return from_ != 0 && now_us >= at_ && now_us - at_ <= (dropped_ ? kSettleUs : kSilentUs);
    }
    void Reset() { *this = Owned{}; }

private:
    std::uint8_t from_ = 0;
    bool dropped_ = false;
    std::uint64_t at_ = 0;
    Vec3 place_{};
    std::optional<Vec3> shown_;  // where it was last put
};

}  // namespace CoopHookPull
