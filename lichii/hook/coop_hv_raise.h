// SPDX-License-Identifier: GPL-3.0-or-later
// Heroes vs Villains, the Malice raise (docs/heroes-villains.md "The Malice raise"; design-hv-open-options-0152 M2):
// which enemy a spirit's raise copies (the model), where the new one rises, the one open RAISE_ASK, and the enemies the
// server allowed until they leave the scene. Pure: coop_heroes_villains_game.cpp keeps one List under its mutex, the
// objects walk (coop_objects.cpp) hands the made ones to the spawn director. Test: tests/lichii/hv_raise_test.cpp.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/protocol/heroes_villains.hpp"

namespace CoopHvRaise {

using Point = std::array<float, 3>;

inline constexpr float kReachM = 6.0f;    // the model is this near the spirit (the server: the place within 8 m of it)
inline constexpr float kBesideM = 1.5f;   // the new one rises this far from the model, toward the spirit
inline constexpr std::uint64_t kAnswerMs = 3000;    // an answer later than this makes nothing
inline constexpr std::uint64_t kAskGapMs = 1200;    // from ask to ask (the server drops a second one within 1 s)
inline constexpr std::uint64_t kBindWaitMs = 4000;  // not made this long after the answer: given up

// A kind a raise may copy: one a Villain takes, but for the enemy on a wall (1.5 m beside it is thin air) and the Poe
// sisters (each one is a step of her temple's puzzle: a second one's death must not count for it).
inline bool CanRaise(std::string_view name) {
    return coop::protocol::hv_kind(name) && name != "Enemy_Skullwalltula" && name != "Enemy_Poe_Amy" &&
           name != "Enemy_Poe_Beth" && name != "Enemy_Poe_Joelle";
}

inline float Distance2(const Point& a, const Point& b) {
    float d2 = 0.0f;
    for (std::size_t i = 0; i < 3; ++i) d2 += (a[i] - b[i]) * (a[i] - b[i]);
    return d2;  // (a place not finite gives NaN: within no reach)
}

// The model: the nearest living, shared enemy of a kind above within kReachM of the spirit, but for those `hidden`
// (another Villain is in them). E: CoopHvGame::Seen.
template <class E, class Hidden>
const E* PickModel(const std::vector<E>& enemies, const Point& spirit, Hidden hidden) {
    const E* best = nullptr;
    float best_d2 = 0.0f;
    for (const E& e : enemies) {
        if (e.life <= 0 || !e.id || !CanRaise(e.name) || hidden(e)) continue;
        const float d2 = Distance2(e.at, spirit);
        if (!(d2 <= kReachM * kReachM) || (best != nullptr && d2 >= best_d2)) continue;
        best = &e;
        best_d2 = d2;
    }
    return best;
}

// Where the new one rises: kBesideM from the model along the ground toward the spirit, at the model's height (a floor
// the game stands that kind on). The spirit right over it: along z.
inline Point SpotBeside(const Point& model, const Point& spirit) {
    float dx = spirit[0] - model[0], dz = spirit[2] - model[2];
    const float len = std::sqrt(dx * dx + dz * dz);
    if (len < 0.05f) {
        dx = 0.0f;
        dz = 1.0f;
    } else {
        dx /= len;
        dz /= len;
    }
    return {model[0] + dx * kBesideM, model[1], model[2] + dz * kBesideM};
}

struct Made {
    std::uint64_t key = 0;  // the director's (1 on, unique for this game run)
    std::string name;
    Point at{};
    std::uint64_t asked_ms = 0;  // allowed then
    std::uint64_t address = 0;   // its actor, once made
};

class List {
public:
    enum class Answered : std::uint8_t { none, refused, allowed, late };

    // A new ask, or nothing: one is open, or the last is too near.
    std::optional<std::uint8_t> Ask(std::string name, const Point& at, std::uint64_t now_ms) {
        if (open_ && now_ms - open_->ms < kAnswerMs) return std::nullopt;
        if (last_ms_ && now_ms - *last_ms_ < kAskGapMs) return std::nullopt;
        number_ = number_ == 255 ? std::uint8_t{1} : static_cast<std::uint8_t>(number_ + 1);
        open_ = Open{number_, std::move(name), at, now_ms};
        last_ms_ = now_ms;
        return number_;
    }
    // MALICE_STATE's answer to ask `number`. Allowed: it is on the made list now.
    Answered Answer(std::uint8_t number, bool allowed, std::uint64_t now_ms) {
        if (number == 0) return Answered::none;
        if (!open_ || open_->number != number) return allowed ? Answered::late : Answered::none;
        const Open o = std::move(*open_);
        open_.reset();
        if (!allowed) return Answered::refused;
        if (now_ms - o.ms > kAnswerMs) return Answered::late;
        made_.push_back({next_key_++, o.name, o.at, now_ms, 0});
        return Answered::allowed;
    }
    // The scene our Link is in: another one took its actors along, and an open ask's place.
    void Scene(std::string_view scene) {
        if (scene == scene_) return;
        scene_ = scene;
        Forget();
    }
    // The director's live actors by our keys: those newly made.
    std::vector<Made> Bind(const std::map<std::uint64_t, std::uint64_t>& live) {
        std::vector<Made> bound;
        for (Made& m : made_) {
            const auto it = m.address == 0 ? live.find(m.key) : live.end();
            if (it == live.end() || it->second == 0) continue;
            m.address = it->second;
            bound.push_back(m);
        }
        return bound;
    }
    // A whole walk's actors: one that left it is off the list; one not made in time is given up (answered).
    std::vector<Made> Keep(const std::vector<std::uint64_t>& actors, std::uint64_t now_ms) {
        std::vector<Made> given_up;
        std::erase_if(made_, [&](const Made& m) {
            if (m.address != 0) return std::find(actors.begin(), actors.end(), m.address) == actors.end();
            if (now_ms - m.asked_ms < kBindWaitMs) return false;
            given_up.push_back(m);
            return true;
        });
        return given_up;
    }
    const std::vector<Made>& All() const { return made_; }
    // The connection ended: no answer comes.
    void DropAsk() { open_.reset(); }
    void Forget() {
        open_.reset();
        made_.clear();
    }

private:
    struct Open {
        std::uint8_t number = 0;
        std::string name;
        Point at{};
        std::uint64_t ms = 0;
    };
    std::optional<Open> open_;
    std::optional<std::uint64_t> last_ms_;
    std::uint8_t number_ = 0;
    std::uint64_t next_key_ = 1;
    std::string scene_;
    std::vector<Made> made_;
};

// A raised enemy is not taken as it rises, though it may rise on the spirit: only once the spirit has been off it.
class Risen {
public:
    void Add(std::uint64_t actor) { all_.push_back({actor, false}); }
    bool Holds(std::uint64_t actor) const {
        return std::any_of(all_.begin(), all_.end(), [actor](const One& o) { return o.actor == actor; });
    }
    // The walk's living enemies and whether the spirit touches each. One not in a walk yet waits for it.
    template <class E, class Touched>
    void Step(const std::vector<E>& enemies, Touched touched) {
        std::erase_if(all_, [&](One& o) {
            const auto e = std::find_if(enemies.begin(), enemies.end(), [&](const E& s) { return s.actor == o.actor; });
            if (e == enemies.end()) return o.seen;
            o.seen = true;
            return !touched(*e);
        });
    }

private:
    struct One {
        std::uint64_t actor = 0;
        bool seen = false;
    };
    std::vector<One> all_;
};

}  // namespace CoopHvRaise
