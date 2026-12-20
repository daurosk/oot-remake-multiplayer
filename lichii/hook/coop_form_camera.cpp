// The camera while a form is on (row 458): see coop_form_camera.h.
#include "coop_form_camera.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace CoopFormCamera {

std::optional<float> RadiusFor(std::optional<float> radius, bool locked, bool ease_on_lock) {
    return locked && ease_on_lock ? std::nullopt : radius;
}

bool LockEases() {
    static const bool on = [] {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t size = 0;
        if (_dupenv_s(&value, &size, "LICHII_COOP_FORM_CAMERA_LOCK_EASE") != 0 || value == nullptr) {
            return false;
        }
        const bool yes = value[0] == '1';
        std::free(value);
        return yes;
#else
        const char* value = std::getenv("LICHII_COOP_FORM_CAMERA_LOCK_EASE");  // NOLINT(concurrency-mt-unsafe): once
        return value != nullptr && value[0] == '1';
#endif
    }();
    return on;
}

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
    const std::lock_guard<std::mutex> lock(mu_);
    return NowLocked(now_ms);
}

Factors Glide::Target() const {
    const std::lock_guard<std::mutex> lock(mu_);
    return to_;
}

std::optional<float> Glide::Radius() const {
    const std::lock_guard<std::mutex> lock(mu_);
    return want_;
}

Factors Glide::Step(std::optional<float> radius, bool event, std::uint64_t now_ms) {
    const std::lock_guard<std::mutex> lock(mu_);
    return StepLocked(radius, event, now_ms);
}

bool Glide::TakeSettled(std::uint64_t now_ms) {
    const std::lock_guard<std::mutex> lock(mu_);
    return TakeSettledLocked(now_ms);
}

Glide::Frame Glide::StepAll(std::optional<float> radius, bool event, std::uint64_t now_ms) {
    const std::lock_guard<std::mutex> lock(mu_);
    Frame out;
    out.factors = StepLocked(radius, event, now_ms);
    out.settled = TakeSettledLocked(now_ms);
    out.target = to_;
    out.radius = want_;
    return out;
}

Factors Glide::NowLocked(std::uint64_t now_ms) const {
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

Factors Glide::StepLocked(std::optional<float> radius, bool event, std::uint64_t now_ms) {
    if (event) {
        want_.reset();
        from_ = to_ = Factors{};
        start_ms_ = now_ms;
        note_ = false;
        return to_;
    }
    if (radius != want_) {
        from_ = NowLocked(now_ms);
        to_ = radius ? FromRadius(*radius) : Factors{};
        want_ = radius;
        start_ms_ = now_ms;
        note_ = !to_.AtRest();
    }
    return NowLocked(now_ms);
}

bool Glide::TakeSettledLocked(std::uint64_t now_ms) {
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

std::array<float, 3> FollowRef(const std::array<float, 3>& link, const std::optional<std::array<float, 3>>& lead) {
    if (!lead) return link;
    const auto& l = *lead;
    if (!std::isfinite(l[0]) || !std::isfinite(l[1]) || !std::isfinite(l[2])) return link;
    if (!(std::sqrt(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]) <= kMaxLeadM)) return link;
    return {link[0] - l[0], link[1] - l[1], link[2] - l[2]};
}

bool TurnOnto(double eye[3], double target[3], const std::array<float, 3>& body, const std::array<float, 3>& link,
              const std::array<float, 3>& lock, bool event, double* turned_deg) {
    if (event || eye == nullptr || target == nullptr) {
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(body[i]) || !std::isfinite(link[i]) || !std::isfinite(lock[i]) || !std::isfinite(eye[i]) ||
            !std::isfinite(target[i])) {
            return false;
        }
    }
    const double bx = static_cast<double>(lock[0]) - body[0], bz = static_cast<double>(lock[2]) - body[2];
    const double lx = static_cast<double>(lock[0]) - link[0], lz = static_cast<double>(lock[2]) - link[2];
    const double body_m = std::hypot(bx, bz), link_m = std::hypot(lx, lz);
    if (!(body_m >= kTurnMinM) || !(link_m >= kTurnMinM) || !(body_m <= kTurnMaxM)) {
        return false;
    }
    // (yaw = atan2(x, z), as ViewYaw: a turn by a takes yaw y to y + a)
    double a = std::atan2(bx, bz) - std::atan2(lx, lz);
    a = std::remainder(a, 2.0 * 3.14159265358979323846);
    const double c = std::cos(a), s = std::sin(a);
    const double px = link[0], pz = link[2];
    for (double* p : {eye, target}) {
        const double x = p[0] - px, z = p[2] - pz;
        p[0] = px + x * c + z * s;
        p[2] = pz - x * s + z * c;
    }
    if (turned_deg != nullptr) {
        *turned_deg = std::fabs(a) * (180.0 / 3.14159265358979323846);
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

std::optional<std::string> ShiftLog::Step(std::uint64_t form, std::optional<double> moved,
                                          std::optional<double> turned) {
    std::optional<std::string> line;
    if (form != form_) {
        if (form_ != 0) {
            char text[160];
            std::snprintf(text, sizeof text, "form view: shift mean %.2f max %.2f m over %llu frames",
                          frames_ != 0 ? sum_ / static_cast<double>(frames_) : 0.0, max_,
                          static_cast<unsigned long long>(frames_));
            line = text;
            if (turn_frames_ != 0) {
                std::snprintf(text, sizeof text, "; lock turn mean %.1f max %.1f deg over %llu frames",
                              turn_sum_ / static_cast<double>(turn_frames_), turn_max_,
                              static_cast<unsigned long long>(turn_frames_));
                *line += text;
            }
        }
        form_ = form;
        frames_ = 0;
        sum_ = max_ = 0;
        turn_frames_ = 0;
        turn_sum_ = turn_max_ = 0;
    }
    if (form_ != 0 && moved && std::isfinite(*moved)) {
        ++frames_;
        sum_ += *moved;
        max_ = std::max(max_, *moved);
    }
    if (form_ != 0 && turned && std::isfinite(*turned)) {
        ++turn_frames_;
        turn_sum_ += *turned;
        turn_max_ = std::max(turn_max_, *turned);
    }
    return line;
}

ShiftLog& TheShiftLog() {
    static ShiftLog l;
    return l;
}

}  // namespace CoopFormCamera
