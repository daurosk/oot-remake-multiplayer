#pragma once
// design-sync-smoothness-0152 P3: how a copy (another game's enemy, boss, object) is drawn between and past its
// owner's samples. Pure maths, no game types, so the hook and its tests share it:
// - Hermite: the curve through two samples with both their velocities (players already have one: presence.cpp);
//   a pair the curve would bulge on (a velocity far longer than the gap's chord, or a gap over kHermiteMaxSpanUs,
//   a still object's 1 s samples) is joined by a straight line instead, and each axis's tangents are made monotone
//   (the same Fritsch-Carlson cut as presence.cpp limit_tangents, row 391) so it never runs past a sample.
// - RunOn: past the newest sample the copy runs on with its speed falling to 0 at T (half the old distance) and
//   then rests: no full-speed run, then a dead stop, then a snap back.
// - JumpBlend: when the target moves between two draws by more than its speed explains (a lost sample's return,
//   an owner change: the new owner's copy was drawn later), the jump goes into an offset that halves every
//   kHalfLifeUs and is gone under kZeroM. A jump of max or more (a warp, a scene change) is shown at once.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace coop::presence::blend {

using V3 = std::array<float, 3>;

inline constexpr std::uint64_t kHermiteMaxSpanUs = 150'000;  // longer gaps: a straight line
inline constexpr float kHermiteSlackM = 0.05f;                // speed x span may be up to 3 x chord + this
inline constexpr std::uint64_t kHalfLifeUs = 60'000;          // an offset halves this often
inline constexpr float kZeroM = 0.005f;                       // under this an offset is gone
inline constexpr float kJumpSlackM = 0.05f;                   // a move this far past what the speed explains is a jump
inline constexpr float kExplainedFactor = 1.5f;               // a monotone curve runs up to ~1.5x its chord's speed
inline constexpr float kBlendMaxM = 3.0f;                     // a jump this big or more is a real teleport
inline constexpr float kBlendMaxBossM = 6.0f;                 // ... for a boss or one of its parts

inline float Length(const V3& v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
inline bool Finite3(const V3& v) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }

struct Point {
    V3 position{};
    V3 velocity{};  // the derivative of position (units a second)
};

// Lerp between a and b at f (0..1); velocity = chord / span.
inline Point Line(const V3& a, const V3& b, float f, float span_s) {
    Point p;
    for (std::size_t k = 0; k < 3; ++k) {
        p.position[k] = a[k] + (b[k] - a[k]) * f;
        p.velocity[k] = span_s > 0.0f ? (b[k] - a[k]) / span_s : 0.0f;
    }
    return p;
}

// True when the curve may be used for this pair (else the straight line): span within kHermiteMaxSpanUs, both
// speeds finite and neither speed x span over 3 x the chord + kHermiteSlackM.
inline bool HermiteFits(const V3& a, const V3& b, const V3& va, const V3& vb, std::uint64_t span_us) {
    if (span_us == 0 || span_us > kHermiteMaxSpanUs || !Finite3(va) || !Finite3(vb)) {
        return false;
    }
    const float span_s = static_cast<float>(span_us) / 1e6f;
    V3 d{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float limit = 3.0f * Length(d) + kHermiteSlackM;
    return Length(va) * span_s <= limit && Length(vb) * span_s <= limit;
}

// One axis's tangents made monotone (presence.cpp limit_tangents, row 391): none against the chord or on an axis
// that did not move, cut to alpha^2 + beta^2 <= 9.
inline void Monotone(float delta, float t0, float t1, float& out0, float& out1) {
    if (!std::isfinite(delta) || !std::isfinite(t0) || !std::isfinite(t1) || std::fabs(delta) <= 1e-6f) {
        out0 = out1 = 0.0f;
        return;
    }
    float alpha = t0 / delta;
    float beta = t1 / delta;
    if (alpha < 0.0f) alpha = 0.0f;
    if (beta < 0.0f) beta = 0.0f;
    const float r2 = alpha * alpha + beta * beta;
    if (r2 > 9.0f) {
        const float k = 3.0f / std::sqrt(r2);
        alpha *= k;
        beta *= k;
    }
    out0 = alpha * delta;
    out1 = beta * delta;
}

// Between samples a (velocity va) and b (vb), span_us apart, at f (0..1). Falls back to Line when !HermiteFits.
inline Point Hermite(const V3& a, const V3& b, const V3& va, const V3& vb, float f, std::uint64_t span_us) {
    const float span_s = static_cast<float>(span_us) / 1e6f;
    if (!HermiteFits(a, b, va, vb, span_us)) {
        return Line(a, b, f, span_s);
    }
    const float s = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
    const float s2 = s * s;
    const float s3 = s2 * s;
    const float h00 = 2 * s3 - 3 * s2 + 1, h10 = s3 - 2 * s2 + s, h01 = -2 * s3 + 3 * s2, h11 = s3 - s2;
    const float g00 = 6 * s2 - 6 * s, g10 = 3 * s2 - 4 * s + 1, g01 = -6 * s2 + 6 * s, g11 = 3 * s2 - 2 * s;
    Point p;
    for (std::size_t k = 0; k < 3; ++k) {
        float t0 = 0.0f, t1 = 0.0f;
        Monotone(b[k] - a[k], va[k] * span_s, vb[k] * span_s, t0, t1);
        p.position[k] = h00 * a[k] + h10 * t0 + h01 * b[k] + h11 * t1;
        p.velocity[k] = (g00 * a[k] + g10 * t0 + g01 * b[k] + g11 * t1) / span_s;
    }
    return p;
}

// Past the newest sample p (velocity v) by ahead_us: p + v x (t - t^2 / 2T), speed v x (1 - t/T), resting at T.
inline Point RunOn(const V3& p, const V3& v, std::uint64_t ahead_us, std::uint64_t run_us) {
    Point out{p, {}};
    if (run_us == 0 || !Finite3(v)) {
        return out;
    }
    const float big_t = static_cast<float>(run_us) / 1e6f;
    const float t = static_cast<float>(ahead_us < run_us ? ahead_us : run_us) / 1e6f;
    const float along = t - t * t / (2.0f * big_t);
    const float speed = 1.0f - t / big_t;
    for (std::size_t k = 0; k < 3; ++k) {
        out.position[k] = p[k] + v[k] * along;
        out.velocity[k] = v[k] * speed;
    }
    return out;
}

// One copy's offset (see the top). Draw() each time the copy is placed; Reset() when it is not (no owner, ours,
// held, in our event): the next Draw is a first placement, shown where its target is.
struct JumpBlend {
    V3 offset{};
    V3 target{};
    std::uint64_t at_us = 0;
    bool has = false;
    // Counters for the 30 s smooth line (P0 reads them): blends taken, largest, teleports shown at once.
    std::uint32_t blends = 0;
    std::uint32_t jumps = 0;
    float blend_max_m = 0.0f;

    void Reset() {
        offset = {};
        has = false;
    }

    // The place to show for target (moving at target_speed) at now_us. explained_mps: how fast its owner says it
    // moves (the samples' own speeds and the chord between two real samples); a move between two draws beyond
    // kExplainedFactor x that (+ kJumpSlackM) is a jump. max_m: kBlendMaxM or kBlendMaxBossM. shown_speed
    // (optional): the derivative actually shown (the target's + the offset's decay).
    V3 Draw(const V3& target_now, const V3& target_speed, float explained_mps, std::uint64_t now_us, float max_m,
            V3* shown_speed = nullptr) {
        const V3 v = Finite3(target_speed) ? target_speed : V3{};
        if (!has || !Finite3(target_now) || now_us < at_us) {
            has = Finite3(target_now);
            offset = {};
            target = target_now;
            at_us = now_us;
            if (shown_speed != nullptr) *shown_speed = v;
            return target_now;
        }
        const std::uint64_t dt_us = now_us - at_us;
        const float dt_s = static_cast<float>(dt_us) / 1e6f;
        const float decay = std::exp2(-static_cast<float>(dt_us) / static_cast<float>(kHalfLifeUs));
        for (float& c : offset) c *= decay;
        const V3 moved{target_now[0] - target[0], target_now[1] - target[1], target_now[2] - target[2]};
        const float move = Length(moved);
        const float legit = (std::isfinite(explained_mps) && explained_mps > 0.0f ? explained_mps : 0.0f) *
                            kExplainedFactor * dt_s;
        if (move >= max_m) {
            offset = {};  // a real teleport: shown at once
            ++jumps;
        } else if (move > legit + kJumpSlackM) {
            // What its speed does not explain goes into the offset: the drawn copy moves on at most that fast.
            const float keep = 1.0f - legit / move;
            for (std::size_t k = 0; k < 3; ++k) offset[k] -= moved[k] * keep;
            const float size = Length(offset);
            if (size >= max_m) {
                offset = {};
                ++jumps;
            } else {
                ++blends;
                if (size > blend_max_m) blend_max_m = size;
            }
        }
        if (Length(offset) < kZeroM) offset = {};
        target = target_now;
        at_us = now_us;
        if (shown_speed != nullptr) {
            // d/dt (offset x 2^(-t/h)) = offset x -ln2/h
            const float k = -0.69314718f / (static_cast<float>(kHalfLifeUs) / 1e6f);
            for (std::size_t i = 0; i < 3; ++i) (*shown_speed)[i] = v[i] + offset[i] * k;
        }
        return {target_now[0] + offset[0], target_now[1] + offset[1], target_now[2] + offset[2]};
    }
};

}  // namespace coop::presence::blend
