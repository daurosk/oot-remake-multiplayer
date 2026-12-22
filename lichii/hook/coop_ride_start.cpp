// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_ride_start.h"

#include <algorithm>

namespace CoopRideStart {

namespace {
// Banc ShadowTemple_Static, placement 0x45506786c4d7d94f; GameDataList Bool 0x706d2e88 (ResetTypeValue 9).
constexpr std::array<Ride, 1> kRides{{
    {"ShadowTemple", "ShadowTemple_RoomB3FB4FJ_Departure", 0x706d2e88, "Obj_ShadowTemple_PaddleShip_A_01",
     {136.604f, 39.262f, -62.207f}, 17},
}};
}  // namespace

std::span<const Ride> Rides() { return kRides; }

const Ride* RideOf(std::string_view scene, std::string_view name) {
    const auto it = std::find_if(kRides.begin(), kRides.end(),
                                 [&](const Ride& r) { return r.scene == scene && r.flag == name; });
    return it == kRides.end() ? nullptr : &*it;
}

const Ride* RideIn(std::string_view scene) {
    const auto it = std::find_if(kRides.begin(), kRides.end(), [&](const Ride& r) { return r.scene == scene; });
    return it == kRides.end() ? nullptr : &*it;
}

bool IsRideActor(std::string_view name) {
    return std::any_of(kRides.begin(), kRides.end(), [&](const Ride& r) { return r.actor == name; });
}

std::string_view Why(Verdict v) {
    switch (v) {
    case Verdict::set: return "set";
    case Verdict::flag_unknown: return "our flag could not be read";
    case Verdict::already_left: return "ours has left already";
    case Verdict::other_room: return "we are in another room";
    case Verdict::not_home: return "our ship is not at its dock";
    }
    return "?";
}

void Decider::Visit(std::string_view scene) {
    if (scene == scene_) return;
    scene_ = scene;
    was_.reset();
    wrote_until_ms_.reset();
}

bool Decider::Local(std::optional<bool> flag_now, std::uint64_t now_ms) {
    const bool rose = flag_now == true && was_ == false;
    was_ = flag_now;
    if (!rose) return false;
    const bool ours = !Pending(now_ms);
    wrote_until_ms_.reset();  // one write, one rise
    return ours;
}

Verdict Decider::Remote(std::optional<bool> flag_now, bool in_room, bool ship_home, std::uint64_t now_ms) const {
    if (!flag_now) return Verdict::flag_unknown;
    if (*flag_now || Pending(now_ms)) return Verdict::already_left;
    if (!in_room) return Verdict::other_room;
    if (!ship_home) return Verdict::not_home;
    return Verdict::set;
}

void Decider::Wrote(std::uint64_t now_ms) { wrote_until_ms_ = now_ms + kWroteMs; }

void Ships::Set(Seen seen) {
    std::lock_guard lock(mutex_);
    seen_ = std::move(seen);
}

bool Ships::AtHome(const Ride& ride) const {
    std::lock_guard lock(mutex_);
    return std::any_of(seen_.begin(), seen_.end(), [&](const auto& s) {
        const float dx = s.second[0] - ride.home[0];
        const float dy = s.second[1] - ride.home[1];
        const float dz = s.second[2] - ride.home[2];
        return s.first == ride.actor && dx * dx + dy * dy + dz * dz <= kHomeM * kHomeM;
    });
}

Ships& TheShips() {
    static Ships ships;
    return ships;
}

}  // namespace CoopRideStart
