// SPDX-License-Identifier: GPL-3.0-or-later
//
// Native puppets N5 (docs/native-puppets.md, "Puppet physics sync"): another player standing on one of our lifts
// is drawn ON it, not sunk into it (going up) or floating over it (going down).
//
// The cause: a copy is drawn where its owner was CoopShowDelay::Us(owner) ago (presence's show delay, at least
// 100 ms; coop_show_delay.h), while our lift is where every game's lift is NOW (coop_platforms.h moves every
// game's platforms in step by the server clock). On a lift that moves v m/s the copy is v x delay off its floor:
// the Jabu-Jabu lift at about 2 m/s puts it 0.2 m inside the floor, and a copy with a body (--puppet-body) is
// then pushed out or warped by the physics every frame.
//
// The fix carries the drawn place by what OUR lift moved over that delay: Carry(lift then, lift now, place)
// (coop_puppet_body.h), "then" = the lift's place delay ago in this game's own record of it. Which lift the
// copy stands on is asked of that same "then" place, with the footprint CoopLiftRide gives a rider (#65:
// kRideRadiusM / kRideBelowM / kRideAboveM around the lift's actor position), so a copy is carried by the lift
// it stood on when the sample was made, never by one that has since come up under it.
//
// The lifts are the ones the objects walk already finds for #65 (CoopLiftRide::IsRideLift: ElevatorLift_ and
// MoveFloor_ actors); they move without turning, so they are fed no yaw (Pose::yaw 0: a pure carry). The Shadow
// Temple ship (coop_ride_start.h) is carried too, with its yaw and a footprint of its own: its origin is far under
// its deck and the deck is 45 m long.
// LICHII_COOP_PUPPET_CARRY=0 turns it off (the objects walk then feeds nothing).
//
// No emulator code: tested in tests/lichii/puppet_body_test.cpp.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop_puppet_body.h"

namespace CoopPlatformCarry {

using Vec3 = CoopPuppetBody::Vec3;

// The footprint of a rider (the same numbers as CoopLiftRide's kRide*: one rule for "stands on our lift").
inline constexpr float kRadiusM = 1.8f;
inline constexpr float kBelowM = 0.5f;
inline constexpr float kAboveM = 2.5f;
// A lift not seen by the walk this long is gone (the walk runs every two frames; a scene change clears).
inline constexpr std::uint64_t kGoneMs = 500;
// A carry larger than this is not a lift's move over a show delay (a lift record that jumped: a respawn,
// a reset): nothing is carried. The fastest lift moves ~2 m/s; a show delay over 1 s is a broken link.
inline constexpr float kMaxCarryM = 2.0f;

// Where a player stands on a platform, around its actor position: a circle, or a box in the platform's own axes
// (turned with it) for a floor too long for one.
struct Footprint {
    float below = kBelowM;
    float above = kAboveM;
    float radius = kRadiusM;  // 0: the box
    float min_x = 0.0f;
    float max_x = 0.0f;
    float min_z = 0.0f;
    float max_z = 0.0f;
};
inline constexpr Footprint kLiftFootprint{};
// The Shadow Temple ship (design-census-ship-0152): its hull's box, and its deck about 6.4 to 7 m over its origin
// (the hull's side and the water under the deck are not on it).
inline constexpr Footprint kShipFootprint{-5.0f, 12.0f, 0.0f, -24.1f, 21.1f, -12.1f, 12.0f};

struct Lift {
    std::uint64_t address = 0;
    Vec3 at{};
    float yaw = 0.0f;
    Footprint footprint{};
};

inline bool Stands(const Vec3& place, const CoopPuppetBody::Pose& lift, const Footprint& f = kLiftFootprint) {
    const float dx = place[0] - lift.at[0];
    const float dz = place[2] - lift.at[2];
    const float dy = place[1] - lift.at[1];
    if (dy < -f.below || dy > f.above) {
        return false;
    }
    if (f.radius > 0.0f) {
        return dx * dx + dz * dz <= f.radius * f.radius;
    }
    // Into the platform's axes: the turn of CoopPuppetBody::Carry, back.
    const float c = std::cos(lift.yaw);
    const float s = std::sin(lift.yaw);
    const float x = dx * c - dz * s;
    const float z = dx * s + dz * c;
    return x >= f.min_x && x <= f.max_x && z >= f.min_z && z <= f.max_z;
}

class Store {
public:
    // The objects walk (any thread): our lifts and their places now.
    void Feed(const std::vector<Lift>& lifts, std::uint64_t now_ms) {
        std::lock_guard lock(mutex_);
        for (const Lift& l : lifts) {
            Kept& k = kept_[l.address];
            k.history.Push(now_ms, CoopPuppetBody::Pose{l.at, l.yaw});
            k.footprint = l.footprint;
            k.seen_ms = now_ms;
        }
        for (auto it = kept_.begin(); it != kept_.end();) {
            it = now_ms > it->second.seen_ms + kGoneMs ? kept_.erase(it) : std::next(it);
        }
    }
    // The drawn place of a copy shown `delay_ms` late, carried by the lift it stood on then; unset when it
    // stood on none of ours (or the lift's record does not reach that far back).
    std::optional<Vec3> Carried(const Vec3& place, std::uint64_t delay_ms, std::uint64_t now_ms) const {
        if (delay_ms == 0 || delay_ms > now_ms) {
            return std::nullopt;
        }
        std::lock_guard lock(mutex_);
        for (const auto& [address, k] : kept_) {
            const auto then = k.history.At(now_ms - delay_ms);
            const auto at = k.history.At(now_ms);
            if (now_ms > k.seen_ms + kGoneMs || !then || !at || !Stands(place, *then, k.footprint)) {
                continue;
            }
            const Vec3 out = CoopPuppetBody::Carry(*then, *at, place);
            if (!CoopPuppetBody::Finite(out) || CoopPuppetBody::Length(CoopPuppetBody::Sub(out, place)) > kMaxCarryM) {
                return std::nullopt;
            }
            return out;
        }
        return std::nullopt;
    }
    void Clear() {
        std::lock_guard lock(mutex_);
        kept_.clear();
    }

private:
    struct Kept {
        CoopPuppetBody::PoseHistory<> history;
        std::uint64_t seen_ms = 0;
        Footprint footprint{};
    };
    mutable std::mutex mutex_;
    std::map<std::uint64_t, Kept> kept_;
};

// fix-owner-dodongo-entry-pillar-0152 (owner 12-21: Dodongo's Cavern's rising pillar stopped moving with both players
// on it). A motor lift is a physics slider with little force (Dodongo's: MoveForce 1), and the lifts are put in step
// pause by pause (coop_counters.h), not height by height: the other player's place on THEIR lift can be metres under
// the floor of ours. The copy's body is moved by the game's setter, a teleport, so it was put back inside our lift
// every frame, against the motor. One rule: a copy's body is never put inside the solid of our motor lift. A place
// inside it goes on top (at most the lift's travel up: the most their lift can be lower), any other overlap goes out
// sideways. The solid is the lift's own collision shape (coop_lift_solids.inc, tools/puppet_pack/lift_solids.py), so
// a player really under a lift (the Water Temple's float floor) keeps the place. The body only: the picture stays on
// their place. Lifts of any other motion type are moved by place (no body can hold them) and are not in the table.
struct Solid {
    std::string_view name;
    float bottom = 0.0f;  // from the lift's actor place, metres
    float top = 0.0f;
    float travel = 0.0f;  // MoveDistance; 0: not known, nobody is put on top
    std::size_t points = 0;
    std::array<std::array<float, 2>, 20> outline{};  // from above (x, z), counterclockwise
};
inline constexpr Solid kSolids[] = {
#include "coop_lift_solids.inc"
};
inline const Solid* SolidOf(std::string_view name) {
    if (!name.starts_with("Obj_")) {
        return nullptr;
    }
    for (const Solid& s : kSolids) {
        if (s.name == name) {
            return &s;
        }
    }
    return nullptr;
}

// Feet this deep under the shape's highest point still stand on it: the walked floor of Dodongo's pillar is 0.03 m
// under its highest corner.
inline constexpr float kSinkM = 0.05f;
// The walk sees a lift every two frames and the setter's teleport lands a frame later: a rising lift's top is taken
// this much further on, never more than kMaxLeadM.
inline constexpr std::uint64_t kLeadMs = 50;
inline constexpr float kMaxLeadM = 0.2f;
// A lift that stands still this long well away from both ends of its way is stopped by its motor, not by a wait.
inline constexpr std::uint64_t kStoppedMs = 3000;
inline constexpr std::uint32_t kSaidStops = 8;  // a lift's mid-way stops said in the log, each with its "moves again"
inline constexpr float kMidWayM = 0.4f;  // over the slow last stretch of Dodongo's pillar (DecelDistance 0.25)

struct MotorLift {
    std::uint64_t address = 0;
    const Solid* solid = nullptr;
    Vec3 at{};
    float yaw = 0.0f;  // radians, about the up axis
};

enum class Out : std::uint8_t { no, top, aside };
struct KeptOut {
    Vec3 place{};
    Out how = Out::no;
    std::string_view lift;
};

// How far (x, z) is outside the outline (negative: inside), and the way out of its nearest edge.
inline float OutsideBy(const Solid& s, float x, float z, std::array<float, 2>& way) {
    float worst = -1e9f;      // the edge it is least inside of (inside: that edge's distance)
    float nearest = 1e9f;     // outside: the nearest point of the outline
    std::array<float, 2> near_way{};
    for (std::size_t i = 0; i < s.points; ++i) {
        const auto& a = s.outline[i];
        const auto& b = s.outline[(i + 1) % s.points];
        const float ex = b[0] - a[0];
        const float ez = b[1] - a[1];
        const float len = std::sqrt(ex * ex + ez * ez);
        if (!(len > 0.0f)) {
            continue;
        }
        const float off = ((x - a[0]) * ez - (z - a[1]) * ex) / len;  // counterclockwise: outside is positive
        if (off > worst) {
            worst = off;
            way = {ez / len, -ex / len};
        }
        const float t = std::clamp(((x - a[0]) * ex + (z - a[1]) * ez) / (len * len), 0.0f, 1.0f);
        const float dx = x - (a[0] + ex * t);
        const float dz = z - (a[1] + ez * t);
        const float far = std::sqrt(dx * dx + dz * dz);
        if (far < nearest) {
            nearest = far;
            near_way = far > 1e-4f ? std::array<float, 2>{dx / far, dz / far} : std::array<float, 2>{ez / len, -ex / len};
        }
    }
    if (worst <= 0.0f) {
        return worst;
    }
    way = near_way;
    return nearest;
}

class Solids {
public:
    // The objects walk: our motor lifts now. Returns the lines for the log.
    std::vector<std::string> Feed(const std::vector<MotorLift>& lifts, std::uint64_t now_ms) {
        std::vector<std::string> notes;
        std::lock_guard lock(mutex_);
        for (const MotorLift& l : lifts) {
            if (l.solid == nullptr || !CoopPuppetBody::Finite(l.at)) {
                continue;
            }
            auto [it, fresh] = kept_.try_emplace(l.address);
            Kept& k = it->second;
            const float y = l.at[1];
            if (fresh || k.lift.solid != l.solid) {
                k = Kept{};
                k.low = k.high = k.moved_y = y;
                k.moved_ms = now_ms;
            } else if (now_ms > k.seen_ms) {
                const float speed = (y - k.lift.at[1]) / static_cast<float>(now_ms - k.seen_ms);
                k.rise_per_ms = std::max(speed, 0.0f);
            }
            k.lift = l;
            k.seen_ms = now_ms;
            k.low = std::min(k.low, y);
            k.high = std::max(k.high, y);
            if (std::fabs(y - k.moved_y) > 0.01f) {
                k.moved_y = y;
                k.moved_ms = now_ms;
                if (k.stopped) {
                    k.stopped = false;
                    if (k.stops <= kSaidStops) {
                        notes.push_back(std::string(l.solid->name) + ": moves again");
                    }
                }
            } else if (!k.stopped && now_ms >= k.moved_ms + kStoppedMs && y > k.low + kMidWayM &&
                       y < k.high - kMidWayM) {
                k.stopped = true;
                if (++k.stops > kSaidStops) {
                    continue;  // (a lift that rests between floors: said often enough)
                }
                char buf[200];
                std::snprintf(buf, sizeof(buf),
                              ": stopped mid-way (%.2f m over its lowest, %.2f m under its highest place): its motor or "
                              "a stopped game, not a wait",
                              y - k.low, k.high - y);
                notes.push_back(std::string(l.solid->name) + buf);
            }
        }
        std::erase_if(kept_, [now_ms](const auto& p) { return now_ms > p.second.seen_ms + kGoneMs; });
        return notes;
    }
    // Where a copy's body goes: `body.feet`, or out of the motor lift of ours it would be inside of.
    KeptOut KeepOut(const CoopPuppetBody::Capsule& body, std::uint64_t now_ms) const {
        KeptOut out{body.feet, Out::no, {}};
        if (!CoopPuppetBody::Finite(body.feet)) {
            return out;
        }
        std::lock_guard lock(mutex_);
        for (const auto& [address, k] : kept_) {
            if (now_ms > k.seen_ms + kGoneMs) {
                continue;
            }
            const Solid& s = *k.lift.solid;
            const float feet = body.feet[1];
            const float top = k.lift.at[1] + s.top;
            const float bottom = k.lift.at[1] + s.bottom;
            if (feet >= top - kSinkM || feet + body.height <= bottom + CoopPuppetBody::kYieldSlackM) {
                continue;
            }
            const float dx = body.feet[0] - k.lift.at[0];
            const float dz = body.feet[2] - k.lift.at[2];
            const float c = std::cos(k.lift.yaw);
            const float sn = std::sin(k.lift.yaw);
            std::array<float, 2> way{};
            const float outside = OutsideBy(s, c * dx - sn * dz, sn * dx + c * dz, way);
            if (outside >= body.radius - CoopPuppetBody::kYieldSlackM) {
                continue;
            }
            out.lift = s.name;
            if (outside <= 0.0f && feet >= bottom && top - feet <= s.travel + kSinkM) {
                const float ahead = static_cast<float>((now_ms > k.seen_ms ? now_ms - k.seen_ms : 0) + kLeadMs);
                out.how = Out::top;
                out.place[1] = top + std::min(k.rise_per_ms * ahead, kMaxLeadM);
            } else {
                const float by = body.radius - outside;
                out.how = Out::aside;
                out.place[0] += (c * way[0] + sn * way[1]) * by;
                out.place[2] += (-sn * way[0] + c * way[1]) * by;
            }
            return out;  // the motor lifts of one room stand metres apart: at most one holds a body
        }
        return out;
    }
    void Clear() {
        std::lock_guard lock(mutex_);
        kept_.clear();
    }

private:
    struct Kept {
        MotorLift lift;
        std::uint64_t seen_ms = 0;
        float rise_per_ms = 0.0f;
        float low = 0.0f;   // the lowest and highest place seen
        float high = 0.0f;
        float moved_y = 0.0f;
        std::uint64_t moved_ms = 0;
        bool stopped = false;
        std::uint32_t stops = 0;  // mid-way stops since it was first seen
    };
    mutable std::mutex mutex_;
    std::map<std::uint64_t, Kept> kept_;
};

inline Solids& TheSolids() {
    static Solids solids;
    return solids;
}

inline Store& TheStore() {
    static Store store;
    return store;
}

}  // namespace CoopPlatformCarry
