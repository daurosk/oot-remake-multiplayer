// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains (docs/heroes-villains.md): the pure rules, no game. A Villain's spirit takes an enemy by running
// into it (touch to possess, human answer 1): its place within the enemy's touch reach (flat distance at most the
// kind's museum radius CoopEnemyForms::Kind::camera_radius_m + kTouchExtraM, height within kTouchHeightM) for
// kTouchHoldMs in a row. A form goes as far as it likes within a scene (no leash): the taken enemy is carried at the
// form's place so it stays loaded, and it waits there hidden in the game's own
// "hidden during an event" brain verb, EventAIAndHidden (the BrainVerb enum, coop_enemy_forms.h kFightBrainVerb's
// list: 62).
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace CoopHeroesVillains {

using Place = std::array<float, 3>;  // x, y (up), z: the actor's +0x31c place

inline constexpr float kTouchExtraM = 0.5f;
inline constexpr float kTouchHeightM = 2.0f;
inline constexpr std::uint64_t kTouchHoldMs = 200;
inline constexpr float kCarryM = 0.25f;  // the hidden enemy this far from the form's place is moved onto it
inline constexpr std::int32_t kHiddenBrainVerb = 62;  // EventAIAndHidden

constexpr bool Finite(const Place& p) {
    return p[0] == p[0] && p[1] == p[1] && p[2] == p[2] && p[0] - p[0] == 0.0f && p[1] - p[1] == 0.0f &&
           p[2] - p[2] == 0.0f;
}

// `link` is within the touch reach of an enemy at `enemy` whose museum radius is `radius_m` (0 or less: the reach
// is kTouchExtraM alone).
inline bool Touching(const Place& link, const Place& enemy, float radius_m) {
    if (!Finite(link) || !Finite(enemy)) {
        return false;
    }
    const float reach = (radius_m > 0.0f ? radius_m : 0.0f) + kTouchExtraM;
    const float dx = link[0] - enemy[0];
    const float dz = link[2] - enemy[2];
    return std::fabs(link[1] - enemy[1]) <= kTouchHeightM && dx * dx + dz * dz <= reach * reach;
}

// The hidden enemy is to be moved to the form's place now (a place not finite: never written).
inline bool NeedsCarry(const Place& enemy, const Place& form) {
    if (!Finite(enemy) || !Finite(form)) {
        return false;
    }
    float d2 = 0.0f;
    for (std::size_t i = 0; i < 3; ++i) {
        const float d = form[i] - enemy[i];
        d2 += d * d;
    }
    return d2 > kCarryM * kCarryM;
}

// A possession ends because the place changes: a new scene, an event, or in a dungeon another room (a door, a shutter,
// a crawl: the room's actors unload). Distance alone never ends it.
constexpr bool PlaceEnds(bool new_scene, bool event, bool dungeon, bool new_room) {
    return new_scene || event || (dungeon && new_room);
}

// The touch hold: the same enemy (its key: the actor, or the object id's hash) touched every step for kTouchHoldMs.
// Step answers the key once when the hold is done; a step touching another enemy or none starts again. After a take
// the same key never fires again until a step without it.
// fix-spirit-flight (lane NEXT2-126: after a leave the spirit sat on the ground, "flight off"): the enemy a form just
// gave back stands where the spirit starts, so its touch fired again once the take wait was over and the Villain was
// in it again unasked. Spare(key) keeps that key from firing until a step without it; Reset (the quiet time after an
// end or a refusal) keeps the spare.
// The touched enemy to give TouchHold::Step: the first touched one that is not `spared`, else the spared one (so its
// hold still sees it touched and keeps the spare). Two enemies under the spirit after a leave: the other one is taken
// as usual while the spirit still sits on the one given back. `touched`: per candidate, whether it is touched.
// `spared_touched` (when given): whether the spared one is touched too (TouchHold::Step keeps the spare then).
template <class T, class Touched, class KeyOf>
const T* PickTouched(const std::vector<T>& all, std::uint64_t spared, Touched touched, KeyOf key_of,
                     bool* spared_touched = nullptr) {
    const T* pick = nullptr;
    const T* fallback = nullptr;
    for (const T& e : all) {
        if (!touched(e)) continue;
        if (spared != 0 && key_of(e) == spared) {
            if (!fallback) fallback = &e;
        } else if (!pick) {
            pick = &e;
        }
    }
    if (spared_touched) *spared_touched = fallback != nullptr;
    return pick ? pick : fallback;
}

class TouchHold {
public:
    // `spared_touched`: the spared enemy is touched too, though another one was picked (PickTouched): the spare stays.
    std::optional<std::uint64_t> Step(std::optional<std::uint64_t> touching, std::uint64_t now_ms,
                                      bool spared_touched = false) {
        if (spared_ != 0 && !spared_touched && (!touching || *touching != spared_)) {
            spared_ = 0;  // (left it once: it may be taken again)
        }
        if (!touching || *touching == 0 || *touching == spared_) {
            key_ = 0;
            fired_ = false;
            return std::nullopt;
        }
        if (*touching != key_) {
            key_ = *touching;
            since_ms_ = now_ms;
            fired_ = false;
        }
        if (!fired_ && now_ms - since_ms_ >= kTouchHoldMs) {
            fired_ = true;
            return key_;
        }
        return std::nullopt;
    }
    void Reset() {
        key_ = 0;
        fired_ = false;
    }
    void Spare(std::uint64_t key) {
        Reset();
        spared_ = key;
    }
    // The spared key (0: none). The touch pick prefers any other touched enemy over it (Pick).
    std::uint64_t Spared() const { return spared_; }

private:
    std::uint64_t spared_ = 0;
    std::uint64_t key_ = 0;
    std::uint64_t since_ms_ = 0;
    bool fired_ = false;
};

}  // namespace CoopHeroesVillains
