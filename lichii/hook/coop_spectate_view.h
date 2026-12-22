// SPDX-License-Identifier: GPL-3.0-or-later
// The view of a player who is fully dead (bled out or gave up) and watches another (fix-owner-spectate-camera-low-0152;
// owner: "It shows a point of view from below another player").
//
// The game's camera still follows our own Link, who is held lying where he fell, and it stopped at the ground and walls
// around HIM. hos_coop_view then moves the finished view onto the watched player by watched feet - our feet, so nothing
// placed it against them: an aim point near the ground, an eye tilted up from beside our body (the camera keeps the
// pitch it had, down to -85 degrees), or an eye pulled in close came over as they were, low under the watched player.
// So the moved view is held to what a view of a standing player is: it aims at least kMinAimM above their feet, looks
// down at them by at least kMinDownSin, and stands at least kMinDistanceM away. A view already so is only moved, to the
// bit as before. The turn (the right stick) and any higher or farther view stay the game's.
//
// Pure: no game memory. Only while spectating: a downed player's own view and every other view never come here.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace CoopSpectateView {

using Vec3 = std::array<float, 3>;

// Tuning values (metres, y up), not read from the game.
inline constexpr double kMinAimM = 1.0;       // the aim's height over the watched player's feet (a child's head is above it)
inline constexpr double kMinDownSin = 0.2;    // the eye's rise over the aim per metre of distance (about 11.5 degrees)
inline constexpr double kMinDistanceM = 2.5;  // eye to aim

// What was changed, for the log line.
struct Fixed {
    bool aim = false;
    bool pitch = false;
    bool distance = false;
    bool Any() const { return aim || pitch || distance; }
    bool operator==(const Fixed&) const = default;
};

// Moves the game's view (eye, target: around our Link at `ours`) onto the player at `watched` (both at the feet).
// Values that are not finite: the plain move, as before.
inline Fixed Onto(double eye[3], double target[3], const Vec3& ours, const Vec3& watched) {
    Fixed fixed;
    bool finite = true;
    for (std::size_t i = 0; i < 3; ++i) {
        const float off = watched[i] - ours[i];
        eye[i] += off;
        target[i] += off;
        finite = finite && std::isfinite(eye[i]) && std::isfinite(target[i]);
    }
    if (!finite) return fixed;
    if (const double lowest = static_cast<double>(watched[1]) + kMinAimM; target[1] < lowest) {
        const double up = lowest - target[1];  // the eye goes along: the game's own direction and distance stay
        target[1] += up;
        eye[1] += up;
        fixed.aim = true;
    }
    const double dx = eye[0] - target[0], dy = eye[1] - target[1], dz = eye[2] - target[2];
    const double was = std::sqrt(dx * dx + dy * dy + dz * dz);
    const double flat = std::sqrt(dx * dx + dz * dz);
    fixed.distance = was < kMinDistanceM;
    fixed.pitch = dy < kMinDownSin * was || was <= 0.0;
    if (!fixed.distance && !fixed.pitch) return fixed;
    const double d = std::max(was, kMinDistanceM);
    const double sin_down = was > 0.0 ? std::min(1.0, std::max(dy / was, kMinDownSin)) : kMinDownSin;
    const double cos_down = std::sqrt(1.0 - sin_down * sin_down);
    // Straight up or down has no turn of its own: any will do, +z.
    const double ux = flat > 1e-6 ? dx / flat : 0.0, uz = flat > 1e-6 ? dz / flat : 1.0;
    eye[0] = target[0] + ux * cos_down * d;
    eye[1] = target[1] + sin_down * d;
    eye[2] = target[2] + uz * cos_down * d;
    return fixed;
}

// When the view hook says its line: at the first frame of a watch, then when what is changed differs,
// at most once in kLogMs. Called by the view hook only (one game thread).
class LogGate {
public:
    static constexpr std::uint64_t kLogMs = 5000;
    bool Step(const Fixed& fixed, std::uint64_t now_ms) {
        const bool first = !on_;
        on_ = true;
        if (!first && (fixed == said_ || now_ms < at_ms_ + kLogMs)) return false;
        said_ = fixed;
        at_ms_ = now_ms;
        return true;
    }
    void Off() { on_ = false; }

private:
    bool on_ = false;
    Fixed said_{};
    std::uint64_t at_ms_ = 0;
};

}  // namespace CoopSpectateView
