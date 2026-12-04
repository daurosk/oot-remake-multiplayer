// The camera while a form is on (row 458): see coop_form_camera.h.
#include "coop_form_camera.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>

namespace CoopFormCamera {

Factors FromRadius(float radius_m) {
    Factors f;
    if (!std::isfinite(radius_m)) {
        return f;
    }
    f.k = std::clamp(radius_m / kLinkSizedM, 1.0f, kMaxFactor);
    f.h = std::clamp((radius_m - kLinkSizedM) * kHeightPerM, 0.0f, kMaxHeightM);
    return f;
}

double Near(double game_distance_m) {
    return std::clamp((game_distance_m - kWallNearM) / kWallSpanM, 0.0, 1.0);
}

bool Apply(double eye[3], double target[3], Factors f, Used* used) {
    if (eye == nullptr || target == nullptr) {
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(eye[i]) || !std::isfinite(target[i])) {
            return false;
        }
    }
    if (!std::isfinite(f.k) || !std::isfinite(f.h)) {
        return false;
    }
    const double d[3] = {eye[0] - target[0], eye[1] - target[1], eye[2] - target[2]};
    const double distance = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const double near = Near(distance);
    const double k = 1.0 + (std::max(f.k, 1.0f) - 1.0) * near;
    const double h = std::max(f.h, 0.0f) * near;
    if (used != nullptr) {
        *used = Used{distance, k, h};
    }
    if (distance < kMinDistanceM || (k <= 1.001 && h <= 0.001)) {
        return false;
    }
    target[1] += h;
    for (int i = 0; i < 3; ++i) {
        eye[i] = target[i] + d[i] * k;
    }
    return true;
}

Factors Glide::Now(std::uint64_t now_ms) const {
    const double t = now_ms <= start_ms_ ? 0.0
                                         : std::min(1.0, static_cast<double>(now_ms - start_ms_) / kGlideMs);
    const double s = t * t * (3.0 - 2.0 * t);  // smoothstep
    Factors f;
    f.k = static_cast<float>(from_.k + (to_.k - from_.k) * s);
    f.h = static_cast<float>(from_.h + (to_.h - from_.h) * s);
    if (t >= 1.0) {
        f = to_;  // (exact at the end: rest is k 1, h 0 again, so Apply leaves the game's view)
    }
    return f;
}

Factors Glide::Step(std::optional<float> radius, bool event, std::uint64_t now_ms) {
    if (event) {
        want_.reset();
        from_ = to_ = Factors{};
        start_ms_ = now_ms;
        note_ = false;
        return to_;
    }
    if (radius != want_) {
        from_ = Now(now_ms);
        to_ = radius ? FromRadius(*radius) : Factors{};
        want_ = radius;
        start_ms_ = now_ms;
        note_ = !to_.AtRest();
    }
    return Now(now_ms);
}

bool Glide::TakeSettled(std::uint64_t now_ms) {
    if (!note_ || now_ms < start_ms_ + kGlideMs) {
        return false;
    }
    note_ = false;
    return true;
}

Glide& TheGlide() {
    static Glide g;
    return g;
}

bool ShiftOnto(double eye[3], double target[3], const std::array<float, 3>& body, const std::array<float, 3>& link,
               bool event, double* moved) {
    if (event || eye == nullptr || target == nullptr) {
        return false;
    }
    double d[3];
    for (int i = 0; i < 3; ++i) {
        d[i] = static_cast<double>(body[i]) - static_cast<double>(link[i]);
        if (!std::isfinite(d[i]) || !std::isfinite(eye[i]) || !std::isfinite(target[i])) {
            return false;
        }
    }
    const double length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(length <= kMaxShiftM)) {
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        eye[i] += d[i];
        target[i] += d[i];
    }
    if (moved != nullptr) {
        *moved = length;
    }
    return true;
}

std::optional<float> ViewYaw(const double eye[3], const double target[3]) {
    if (eye == nullptr || target == nullptr) {
        return std::nullopt;
    }
    const double x = target[0] - eye[0], z = target[2] - eye[2];
    if (!std::isfinite(x) || !std::isfinite(z) || !(std::hypot(x, z) > 1e-6)) {
        return std::nullopt;
    }
    return static_cast<float>(std::atan2(x, z));
}

namespace {
std::atomic<float> g_view_yaw{std::numeric_limits<float>::quiet_NaN()};  // NaN: none
}  // namespace

void PublishViewYaw(std::optional<float> yaw) {
    g_view_yaw.store(yaw ? *yaw : std::numeric_limits<float>::quiet_NaN(), std::memory_order_release);
}

std::optional<float> LatestViewYaw() {
    const float v = g_view_yaw.load(std::memory_order_acquire);
    return std::isfinite(v) ? std::optional<float>(v) : std::nullopt;
}

std::optional<std::string> ShiftLog::Step(std::uint64_t form, std::optional<double> moved) {
    std::optional<std::string> line;
    if (form != form_) {
        if (form_ != 0) {
            char text[160];
            std::snprintf(text, sizeof text, "form view: shift mean %.2f max %.2f m over %llu frames",
                          frames_ != 0 ? sum_ / static_cast<double>(frames_) : 0.0, max_,
                          static_cast<unsigned long long>(frames_));
            line = text;
        }
        form_ = form;
        frames_ = 0;
        sum_ = max_ = 0;
    }
    if (form_ != 0 && moved && std::isfinite(*moved)) {
        ++frames_;
        sum_ += *moved;
        max_ = std::max(max_, *moved);
    }
    return line;
}

ShiftLog& TheShiftLog() {
    static ShiftLog l;
    return l;
}

}  // namespace CoopFormCamera
