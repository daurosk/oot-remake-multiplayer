// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_hv_spirit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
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
        if (held_life_ && in.life && *in.life != *held_life_) out.set_life = held_life_;  // (a Hero: his hearts again)
        held_life_.reset();
        at_ = 0;
        return out;
    }
    if (!was_villain_ || in.thrown_out) {
        pick_ = !was_villain_ && !in.thrown_out;
        was_villain_ = true;
        to_nearest_ = true;
        retry_at_ = 0;
    }
    // A fall, a void-out, lava, water: no life is lost, in an enemy or not, and a spirit goes back to a Hero.
    bool hurt = in.void_out && !in.formed;
    if (in.life) {
        if (!held_life_) {
            if (*in.life > 0 && !in.life_owed) held_life_ = in.life;
        } else if (*in.life != *held_life_) {
            out.set_life = held_life_;
            hurt = hurt || (*in.life < *held_life_ && !in.formed);
        }
    }
    if (hurt) {
        to_nearest_ = true;
        pick_ = false;
        retry_at_ = 0;
    }
    // In a boss room before any Hero: out again. (A refused move keeps its wait.)
    if (in.boss_room_alone && !in.formed && !asked_auto_) {
        to_nearest_ = true;
        pick_ = false;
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
        pick_ = false;
        retry_at_ = 0;
    }
    if (in.formed) {
        to_nearest_ = pick_ = false;  // (taken another enemy, or still leaving this one: nothing owed from before)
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
            out.refused = HopRefused::wait;
        } else if (in.free && heroes.empty()) {
            out.refused = HopRefused::no_hero;
        } else if (in.free) {
            auto next = std::find_if(heroes.begin(), heroes.end(), [&](const auto* t) { return t->number > at_; });
            at_ = (next == heroes.end() ? heroes.front() : *next)->number;
            out.hop_to = at_;
            hopped_at_ = in.now_ms;
            to_nearest_ = asked_auto_ = pick_ = false;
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
            to_nearest_ = pick_ = false;
            return out;
        }
    }
    // A side pick with a Hero in our scene (any Hero, downed or not): the new spirit stays where it is (Q3).
    if (pick_ && in.scene) {
        const CoopDbno::Teammate* near = nullptr;
        float near_d2 = 0.0f;
        for (const CoopDbno::Teammate& t : in.heroes) {
            if (t.number == 0 || !t.scene || !coop::protocol::same_place(*t.scene, *in.scene)) continue;
            const float dx = t.position ? (*t.position)[0] - in.position[0] : 0.0f;
            const float dz = t.position ? (*t.position)[2] - in.position[2] : 0.0f;
            if (near == nullptr || dx * dx + dz * dz < near_d2) {
                near = &t;
                near_d2 = dx * dx + dz * dz;
            }
        }
        if (near != nullptr) {
            at_ = near->number;
            to_nearest_ = pick_ = false;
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
    out.refused = HopRefused::none;  // (moved all the same)
    to_nearest_ = pick_ = false;
    asked_auto_ = true;
    return out;
}

std::string HopLine(const Output& out) {
    switch (out.refused) {
    case HopRefused::wait:
        return "Hop: wait " + std::to_string((out.wait_ms + 999) / 1000) + " s";
    case HopRefused::no_hero:
        return "Hop: no Hero to go to right now";
    case HopRefused::none:
        break;
    }
    return {};
}

std::string_view YieldName(YieldWhy why) {
    switch (why) {
    case YieldWhy::event_or_menu:
        return "event_or_menu";
    case YieldWhy::act:
        return "act";
    case YieldWhy::none:
        break;
    }
    return "none";
}

YieldWhy Yield::Step(const YieldInput& in) {
    if (!in.spirit) {
        *this = Yield{};
        return YieldWhy::none;
    }
    if (in.a_act && !act_) {
        act_ = true;
        left_ground_ = false;
        ground_frames_ = 0;
        act_from_ms_ = in.now_ms;
    }
    if (act_) {
        if (in.void_out) {
            act_ = false;  // (fell out: flight again, the fall costs nothing as ever)
        } else if (!in.movable) {
            left_ground_ = true;
            ground_frames_ = 0;
        } else if (left_ground_) {
            if (++ground_frames_ >= kActGroundFrames) act_ = false;
        } else if (in.now_ms - std::min(in.now_ms, act_from_ms_) >= kActNeverMs) {
            act_ = false;  // (the climb or crawl never started)
        }
    }
    if (!in.free) return YieldWhy::event_or_menu;
    return act_ ? YieldWhy::act : YieldWhy::none;
}

std::string SideLine(bool villain, const std::optional<SideMove>& moved, std::size_t count_before,
                     std::size_t count_after, std::size_t enemies_before, std::size_t enemies_after) {
    std::string line = std::string("hv side: now ") + (villain ? "villain" : "hero") + "; moved ";
    if (moved) {
        char d[32];
        std::snprintf(d, sizeof d, "%.1f", moved->distance_m);
        line += "beside player " + std::to_string(moved->player) + ", " + d + " m, same scene " +
                (moved->same_scene ? "y" : "n");
    } else {
        line += "no";
    }
    line += "; difficulty count " + std::to_string(count_before) + " -> " + std::to_string(count_after) +
            "; enemies live " + std::to_string(enemies_before) + " / " + std::to_string(enemies_after);
    return line;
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
