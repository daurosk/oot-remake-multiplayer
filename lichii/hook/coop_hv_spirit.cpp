// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_hv_spirit.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "coop_enemy_forms.h"
#include "coop_teleport.h"
#include "coop/protocol/scene_place.hpp"

namespace CoopHvSpirit {
namespace {

// A Hero a spirit can be moved to: up, in the game, and not in a scene of the other age (/teleport refuses that).
std::vector<const CoopDbno::Teammate*> Reachable(const Input& in) {
    std::vector<const CoopDbno::Teammate*> out;
    for (const CoopDbno::Teammate& t : in.heroes) {
        if (t.number == 0 || t.state != CoopDbno::State::up || !t.in_game) {
            continue;
        }
        const auto theirs = t.scene ? CoopTeleport::AgeOfScene(*t.scene) : std::nullopt;
        if (theirs && in.age && *theirs != *in.age) {
            continue;
        }
        out.push_back(&t);
    }
    std::sort(out.begin(), out.end(), [](const auto* a, const auto* b) { return a->number < b->number; });
    return out;
}

bool Beside(const Input& in, const CoopDbno::Teammate& t) {
    if (!t.scene || !in.scene || !coop::protocol::same_place(*t.scene, *in.scene) || !t.position) {
        return false;
    }
    const float dx = (*t.position)[0] - in.position[0];
    const float dy = (*t.position)[1] - in.position[1];
    const float dz = (*t.position)[2] - in.position[2];
    return dx * dx + dy * dy + dz * dz <= kBesideM * kBesideM;
}

}  // namespace

Output Spirit::Step(const Input& in) {
    Output out;
    const bool pressed = in.button && !was_button_;
    was_button_ = in.button;
    if (!in.villain) {
        was_villain_ = false;
        to_nearest_ = asked_auto_ = false;
        hold_since_.reset();
        hopped_at_.reset();
        held_life_.reset();
        at_ = 0;
        return out;
    }
    if (!was_villain_ || in.thrown_out) {
        was_villain_ = true;
        to_nearest_ = true;
        retry_at_ = 0;
    }
    // A fall, a void-out, lava, water: a spirit loses no life and goes back to a Hero.
    bool hurt = in.void_out && !in.formed;
    if (in.formed) {
        held_life_.reset();  // (in the enemy, our Link's life is the form's rules')
    } else if (in.life) {
        if (held_life_ && *in.life < *held_life_) {
            out.set_life = held_life_;
            hurt = true;
        } else {
            held_life_ = in.life;
        }
    }
    if (hurt) {
        to_nearest_ = true;
        retry_at_ = 0;
    }
    // In a boss room before any Hero: out again. (A refused move keeps its wait.)
    if (in.boss_room_alone && !in.formed && !asked_auto_) {
        to_nearest_ = true;
    }
    if (in.moved) {
        if (!*in.moved && asked_auto_) {
            to_nearest_ = true;
            retry_at_ = in.now_ms + kRetryMs;
        }
        asked_auto_ = false;
    }
    // The button. In an enemy: one press leaves it at once; held on, we then hop to the nearest Hero.
    if (pressed && in.formed) {
        if (in.hit_at_ms && in.now_ms - *in.hit_at_ms < kLeaveHitMs) {
            out.wait_ms = std::uint32_t(kLeaveHitMs - (in.now_ms - *in.hit_at_ms));
        } else {
            out.release = true;
            hold_since_ = in.now_ms;
        }
    }
    if (!in.button) {
        hold_since_.reset();
    } else if (hold_since_ && in.now_ms - *hold_since_ >= kHoldMs && !in.formed) {
        hold_since_.reset();
        to_nearest_ = true;
        retry_at_ = 0;
    }
    if (in.formed) {
        to_nearest_ = false;  // (taken another enemy, or still leaving this one: nothing owed from before)
        return out;
    }

    const std::uint64_t waited = hopped_at_ ? in.now_ms - *hopped_at_ : in.hop_wait_ms;
    const std::uint32_t wait_left =
        waited >= in.hop_wait_ms ? 0 : std::uint32_t(in.hop_wait_ms - waited);
    const std::vector<const CoopDbno::Teammate*> heroes = Reachable(in);

    if (pressed && !out.release) {
        // A spirit's press: the next Hero by player number. The wait after leaving an enemy does not count here.
        if (wait_left > 0) {
            out.wait_ms = wait_left;
        } else if (in.free && !heroes.empty()) {
            auto next = std::find_if(heroes.begin(), heroes.end(), [&](const auto* t) { return t->number > at_; });
            at_ = (next == heroes.end() ? heroes.front() : *next)->number;
            out.hop_to = at_;
            hopped_at_ = in.now_ms;
            to_nearest_ = asked_auto_ = false;
            return out;
        }
    }
    if (!to_nearest_ || !in.free || in.now_ms < retry_at_ || heroes.empty()) {
        return out;
    }
    // Starting beside a Hero. Beside one already: nothing to move. Alone in a boss room, a Hero that near is the other
    // side of the boss door (same scene): move all the same.
    for (const CoopDbno::Teammate* t : heroes) {
        if (!in.boss_room_alone && Beside(in, *t)) {
            at_ = t->number;
            to_nearest_ = false;
            return out;
        }
    }
    const CoopDbno::Teammate* best = nullptr;
    float best_d2 = 0.0f;
    for (const CoopDbno::Teammate* t : heroes) {
        if (!t->scene || !in.scene || !coop::protocol::same_place(*t->scene, *in.scene) || !t->position) {
            continue;
        }
        const float dx = (*t->position)[0] - in.position[0];
        const float dz = (*t->position)[2] - in.position[2];
        if (best == nullptr || dx * dx + dz * dz < best_d2) {
            best = t;
            best_d2 = dx * dx + dz * dz;
        }
    }
    at_ = (best != nullptr ? best : heroes.front())->number;
    out.hop_to = at_;
    to_nearest_ = false;
    asked_auto_ = true;
    return out;
}

CoopDbno::Vec3 Velocity(float stick_x, float stick_y, float forward_x, float forward_z, bool up, bool down) {
    const float push = std::sqrt(stick_x * stick_x + stick_y * stick_y);
    CoopDbno::Vec3 v{};
    if (push >= kStickDead) {
        const float scale = kFlyMps / std::max(push, 1.0f);
        // (right of the camera: forward turned a quarter, Y up)
        v[0] = (forward_x * stick_y - forward_z * stick_x) * scale;
        v[2] = (forward_z * stick_y + forward_x * stick_x) * scale;
    }
    v[1] = (up ? kRiseMps : 0.0f) - (down ? kRiseMps : 0.0f);
    return v;
}

std::optional<float> Height::Step(const CoopDbno::Vec3& at, bool up, bool down, std::uint64_t dt_ms) {
    if (last_) {
        const float dx = at[0] - (*last_)[0], dy = at[1] - (*last_)[1], dz = at[2] - (*last_)[2];
        if (dx * dx + dy * dy + dz * dz > kHeightJumpM * kHeightJumpM) {
            held_.reset();  // (a hop, a door, a load: the height there is the new start)
        }
    }
    last_ = at;
    const float rise = (up ? kRiseMps : 0.0f) - (down ? kRiseMps : 0.0f);
    if (rise != 0.0f) {
        float from = held_.value_or(at[1]);
        if (rise < 0.0f && at[1] > from + kHeightNearM) {
            from = at[1];  // (a floor held the sink: go on from where he is, not from under it)
        }
        held_ = from + rise * static_cast<float>(std::min(dt_ms, kRiseStepMaxMs)) / 1000.0f;
    }
    if (!held_) return std::nullopt;
    if (at[1] > *held_ + kHeightNearM && rise == 0.0f) {
        held_ = at[1];  // (a slope or a step lifted him: that is the height now)
        return std::nullopt;
    }
    if (std::abs(at[1] - *held_) <= kHeightNearM) return std::nullopt;
    return held_;
}

std::optional<CoopDbno::Vec3> PassDoor(const Door& door, const CoopDbno::Vec3& at, const CoopDbno::Vec3& asked,
                                       bool hero_in_boss_room) {
    const float dx = at[0] - door.foot[0];
    const float dy = at[1] - door.foot[1];
    const float dz = at[2] - door.foot[2];
    const float depth = dx * door.face_x + dz * door.face_z;
    const float side = dz * door.face_x - dx * door.face_z;
    const float into = asked[0] * door.face_x + asked[2] * door.face_z;
    if (std::abs(depth) > kDoorReachM || std::abs(side) > kDoorHalfM || dy < -1.0f || dy > kDoorHighM) {
        return std::nullopt;
    }
    // Flying at the doorway, not along it or away.
    if (std::abs(into) < 0.5f || depth * into > 0.0f) {
        return std::nullopt;
    }
    if (door.boss && !hero_in_boss_room) {
        return std::nullopt;
    }
    const float out = into > 0.0f ? kDoorOutM : -kDoorOutM;
    return CoopDbno::Vec3{door.foot[0] - side * door.face_z + out * door.face_x, at[1],
                          door.foot[2] + side * door.face_x + out * door.face_z};
}

bool AReachesGame(std::uint32_t do_action) {
    namespace action = CoopEnemyForms::action;
    return do_action == action::kCrawl || do_action == action::kClimb;
}

std::optional<std::uint64_t> Stuck::Step(std::uint64_t now_ms, const CoopDbno::Vec3& at, const CoopDbno::Vec3& asked) {
    const float speed = std::sqrt(asked[0] * asked[0] + asked[1] * asked[1] + asked[2] * asked[2]);
    if (speed < 0.01f) {
        Reset();
        return std::nullopt;
    }
    const CoopDbno::Vec3 way{asked[0] / speed, asked[1] / speed, asked[2] / speed};
    if (!from_ || way[0] * way_[0] + way[1] * way_[1] + way[2] * way_[2] < kStuckTurn) {
        if (from_) said_ = false;  // (another way: a new question)
        from_ = at;
        way_ = way;
        speed_ = speed;
        since_ms_ = now_ms;
        return std::nullopt;
    }
    const std::uint64_t held = now_ms - std::min(now_ms, since_ms_);
    if (held < kStuckMs) return std::nullopt;
    const float made = (at[0] - (*from_)[0]) * way_[0] + (at[1] - (*from_)[1]) * way_[1] + (at[2] - (*from_)[2]) * way_[2];
    const bool stuck = made < kStuckShare * speed_ * static_cast<float>(held) / 1000.0f;
    from_ = at;
    speed_ = speed;
    since_ms_ = now_ms;
    if (!stuck) {
        said_ = false;
        return std::nullopt;
    }
    if (said_) return std::nullopt;
    said_ = true;
    return held;
}

}  // namespace CoopHvSpirit
