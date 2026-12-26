// SPDX-License-Identifier: GPL-3.0-or-later
// The pose copy (coop_pose.h). No emulator header, so the unit tests build it.
#include "coop_pose.h"
#include "coop_mem_probe.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <set>

#include "coop/net/client.hpp"
#include "coop/protocol/messages/player.hpp"
#include "coop_fairy.h"
#include "coop_puppet.h"
#include "coop_show_delay.h"

namespace CoopPose {

namespace proto = coop::protocol;

// ------------------------------------------------------------------ math

namespace {

Quat Normalised(Quat q) {
    const float n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (!(n > 1e-6f) || !std::isfinite(n)) {
        return {0, 0, 0, 1};
    }
    for (float& v : q) {
        v /= n;
    }
    return q;
}

std::int16_t ToS16(float v, float scale) {
    return static_cast<std::int16_t>(std::lround(std::clamp(v * scale, -32767.0f, 32767.0f)));
}

}  // namespace

// The column-vector convention (v' = M v). Which way the game means its rows
// does not matter: QuatToRows gives back exactly what RowsToQuat was given.
Quat RowsToQuat(const Rows& m) {
    const float m00 = m[0], m01 = m[1], m02 = m[2];
    const float m10 = m[3], m11 = m[4], m12 = m[5];
    const float m20 = m[6], m21 = m[7], m22 = m[8];
    Quat q{};
    const float trace = m00 + m11 + m22;
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        q = {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s};
    } else if (m00 > m11 && m00 > m22) {
        const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q = {0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
    } else if (m11 > m22) {
        const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q = {(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
    } else {
        const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q = {(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
    }
    q = Normalised(q);
    if (q[3] < 0.0f) {
        for (float& v : q) {
            v = -v;
        }
    }
    return q;
}

Rows QuatToRows(const Quat& in) {
    const Quat q = Normalised(in);
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    return {1 - 2 * (y * y + z * z), 2 * (x * y - z * w),     2 * (x * z + y * w),
            2 * (x * y + z * w),     1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
            2 * (x * z - y * w),     2 * (y * z + x * w),     1 - 2 * (x * x + y * y)};
}

std::uint32_t PackRot32(const Quat& in) {
    Quat q = Normalised(in);
    std::uint32_t largest = 0;
    for (std::uint32_t i = 1; i < 4; ++i) {
        if (std::fabs(q[i]) > std::fabs(q[largest])) largest = i;
    }
    if (q[largest] < 0.0f) {
        for (float& v : q) v = -v;
    }
    // The floor of each sent part (at most kRot32Steps - 1, so floor + 1 is still a value).
    std::array<std::uint32_t, 3> low{};
    std::size_t k = 0;
    for (std::uint32_t i = 0; i < 4; ++i) {
        if (i == largest) continue;
        const float unit = (std::clamp(q[i], -kRot32Range, kRot32Range) + kRot32Range) / (2.0f * kRot32Range);
        const float at = std::floor(unit * static_cast<float>(kRot32Steps));
        low[k++] = std::min(static_cast<std::uint32_t>(std::max(0.0f, at)), kRot32Steps - 1);  // max(0, NaN) = 0: no cast of NaN
    }
    // The 8 floor/ceil choices (bit 2: the first sent part, bit 0: the last); plain rounding is one of them.
    std::uint32_t best = 0;
    float best_off = 8.0f;  // above any distance of two unit quaternions (at most 4)
    for (std::uint32_t choice = 0; choice < 8; ++choice) {
        std::uint32_t packed = largest << (3 * kRot32Bits);
        for (std::size_t p = 0; p < 3; ++p) {
            const std::uint32_t v = low[p] + ((choice >> (2 - p)) & 1u);
            packed |= v << ((2 - p) * kRot32Bits);
        }
        // The nearest by the squared distance to q or -q (= 2 - 2|dot|, but exact in float where 1 - |dot| is ~1e-7).
        const Quat d = UnpackRot32(packed);
        float same = 0.0f, flipped = 0.0f;
        for (std::size_t i = 0; i < 4; ++i) {
            same += (q[i] - d[i]) * (q[i] - d[i]);
            flipped += (q[i] + d[i]) * (q[i] + d[i]);
        }
        const float off = std::min(same, flipped);
        if (off < best_off) {
            best_off = off;
            best = packed;
        }
    }
    return best;
}

Quat UnpackRot32(std::uint32_t packed) {
    const std::uint32_t largest = (packed >> (3 * kRot32Bits)) & 3u;
    constexpr std::uint32_t kMask = (1u << kRot32Bits) - 1u;
    Quat q{};
    float sum = 0.0f;
    int shift = 2 * kRot32Bits;
    for (std::uint32_t i = 0; i < 4; ++i) {
        if (i == largest) continue;
        const std::uint32_t v = std::min((packed >> shift) & kMask, kRot32Steps);
        q[i] = static_cast<float>(v) / static_cast<float>(kRot32Steps) * (2.0f * kRot32Range) - kRot32Range;
        sum += q[i] * q[i];
        shift -= kRot32Bits;
    }
    q[largest] = std::sqrt(std::max(0.0f, 1.0f - sum));
    q = Normalised(q);
    if (q[3] < 0.0f) {
        for (float& v : q) v = -v;
    }
    return q;
}

std::array<std::int16_t, 3> PackUnit(const Vec3& v) {
    return {ToS16(v[0], proto::kPoseUnit), ToS16(v[1], proto::kPoseUnit),
            ToS16(v[2], proto::kPoseUnit)};
}

Vec3 UnpackUnit(const std::array<std::int16_t, 3>& v) {
    return {v[0] / proto::kPoseUnit, v[1] / proto::kPoseUnit, v[2] / proto::kPoseUnit};
}

Quat Nlerp(const Quat& a, const Quat& b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    const float sign = dot < 0.0f ? -1.0f : 1.0f;
    Quat q{};
    for (std::size_t i = 0; i < 4; ++i) {
        q[i] = a[i] * (1.0f - t) + sign * b[i] * t;
    }
    return Normalised(q);
}

std::uint32_t SkeletonId(std::uint32_t bone_count, std::string_view model_name) {
    std::uint32_t hash = 2166136261u;  // FNV-1a
    for (const char c : model_name) {
        hash = (hash ^ static_cast<std::uint8_t>(c)) * 16777619u;
    }
    if (bone_count > 0x1ffu) {  // (the count does not fit its 9 bits: "bigger than a piece" stays true, the hash has it)
        hash = (hash ^ bone_count) * 16777619u;
        bone_count = 0x1ffu;
    }
    return (bone_count & 0x1ffu) | (hash << 9);
}

std::uint32_t LayoutSkeletonId(std::uint32_t bone_count, std::string_view model_name, std::uint32_t layout) {
    const std::uint32_t id = SkeletonId(bone_count, model_name);
    return layout == 0 ? id : (id & 0x1ffu) | ((((id >> 9) ^ layout) * 16777619u) << 9);
}

std::uint32_t BoneCountOf(std::uint32_t skeleton) {
    return skeleton & 0x1ffu;
}

std::uint32_t NaviSkeletonId(std::uint32_t bone_count) {
    return SkeletonId(bone_count, kNaviActor);
}

namespace {

bool SameBones(const Pose& a, const Pose& b) {
    if (a.skeleton != b.skeleton || a.bones.size() != b.bones.size()) return false;
    for (std::size_t i = 0; i < a.bones.size(); ++i) {
        const BonePose& x = a.bones[i];
        const BonePose& y = b.bones[i];
        if (x.bone != y.bone || x.rotation.has_value() != y.rotation.has_value() ||
            x.translation.has_value() != y.translation.has_value() ||
            x.scale.has_value() != y.scale.has_value()) {
            return false;
        }
    }
    return true;
}

// `now` has every bone and part of `old` (same skeleton), and maybe more.
bool Grows(const Pose& old, const Pose& now) {
    if (old.skeleton != now.skeleton || old.bones.size() > now.bones.size()) return false;
    std::size_t j = 0;
    for (const BonePose& x : old.bones) {
        while (j < now.bones.size() && now.bones[j].bone < x.bone) ++j;
        if (j == now.bones.size() || now.bones[j].bone != x.bone) return false;
        const BonePose& y = now.bones[j];
        if ((x.rotation && !y.rotation) || (x.translation && !y.translation) || (x.scale && !y.scale)) {
            return false;
        }
    }
    return true;
}

// `old` with the bones and parts only `now` has, as `now` has them (nothing earlier is known),
// so it blends with `now` (SameBones).
Pose Grown(Pose old, const Pose& now) {
    Pose out = now;
    std::size_t i = 0;
    for (BonePose& y : out.bones) {
        while (i < old.bones.size() && old.bones[i].bone < y.bone) ++i;
        if (i == old.bones.size() || old.bones[i].bone != y.bone) continue;
        BonePose& x = old.bones[i];
        if (x.rotation) y.rotation = x.rotation;
        if (x.translation) y.translation = x.translation;
        if (x.scale) y.scale = x.scale;
        y.flags = x.flags;
    }
    return out;
}

Vec3 Lerp(const Vec3& a, const Vec3& b, float t) {
    return {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
}

// `b` with each part taken `t` of the way from `o` (same bones).
Pose Blend(const Pose& o, const Pose& b, float t) {
    Pose out = b;
    for (std::size_t i = 0; i < out.bones.size(); ++i) {
        BonePose& x = out.bones[i];
        const BonePose& y = o.bones[i];
        if (x.rotation) x.rotation = Nlerp(*y.rotation, *x.rotation, t);
        if (x.translation) x.translation = Lerp(*y.translation, *x.translation, t);
        if (x.scale) x.scale = Lerp(*y.scale, *x.scale, t);
        if (t < 0.5f) x.flags = y.flags;
    }
    return out;
}

}  // namespace

void Track::Push(Pose pose, std::uint64_t now_ms, std::uint64_t made_ms, const std::vector<std::uint16_t>* sent) {
    // jitter-3: timed poses by their made time; another bone list or an
    // untimed pose starts them over; one not newer (out of order) is left out.
    // puppet-smooth-a-2: a pose that only adds bones or parts (a bone that moved for the first
    // time, the rest of a first pose the bone budget split) grows the kept ones instead: starting
    // over held the whole puppet kShowDelayMs, then jumped it.
    if (made_ms != 0 && !timed_.empty() && !SameBones(timed_.back().second, pose) &&
        Grows(timed_.back().second, pose)) {
        for (auto& kept : timed_) kept.second = Grown(std::move(kept.second), pose);
    }
    if (newest_ && !SameBones(*newest_, pose) && Grows(*newest_, pose)) {
        newest_ = Grown(std::move(*newest_), pose);
    }
    if (made_ms == 0 || (!timed_.empty() && !SameBones(timed_.back().second, pose))) {
        timed_.clear();
        timed_sent_.clear();
    }
    if (made_ms != 0 && (timed_.empty() || made_ms > timed_.back().first)) {
        if (timed_.size() >= kKeepPoses) {
            timed_.erase(timed_.begin());
            timed_sent_.erase(timed_sent_.begin());
        }
        timed_.emplace_back(made_ms, pose);
        std::optional<std::vector<std::uint16_t>> bones;
        if (sent != nullptr) {
            bones = *sent;
            std::sort(bones->begin(), bones->end());
        }
        timed_sent_.push_back(std::move(bones));
    }
    if (newest_ && SameBones(*newest_, pose)) {
        older_ = std::move(newest_);
        older_ms_ = newest_ms_;
    } else {
        older_.reset();
    }
    newest_ = std::move(pose);
    newest_ms_ = now_ms;
}

namespace {

const BonePose* FindBone(const Pose& pose, std::uint16_t bone) {
    const auto it = std::lower_bound(pose.bones.begin(), pose.bones.end(), bone,
                                     [](const BonePose& b, std::uint16_t n) { return b.bone < n; });
    return it != pose.bones.end() && it->bone == bone ? &*it : nullptr;
}

float MostOf(const std::optional<Vec3>& a, const std::optional<Vec3>& b) {
    if (!a || !b) return 0.0f;
    return std::max({std::fabs((*a)[0] - (*b)[0]), std::fabs((*a)[1] - (*b)[1]), std::fabs((*a)[2] - (*b)[2])});
}

// idle-twitch: a bone's step slow enough over `seconds` to be eased (the same parts on both).
// The same parts and flags on both: one can be blended into the other.
bool SameParts(const BonePose& a, const BonePose& b) {
    return a.rotation.has_value() == b.rotation.has_value() &&
           a.translation.has_value() == b.translation.has_value() &&
           a.scale.has_value() == b.scale.has_value() && a.flags == b.flags;
}

bool SlowStep(const BonePose& from, const BonePose& to, float seconds) {
    if (!SameParts(from, to)) return false;
    if (from.rotation) {
        const Quat& a = *from.rotation;
        const Quat& b = *to.rotation;
        const float d = std::fabs(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]);
        if (2.0f * std::acos(std::min(d, 1.0f)) > kRampRad * seconds) return false;
    }
    return MostOf(from.translation, to.translation) <= kRampUnit * seconds &&
           MostOf(from.scale, to.scale) <= kRampUnit * seconds;
}

BonePose Between(const BonePose& from, const BonePose& to, float t) {
    BonePose out = to;
    if (out.rotation) out.rotation = Nlerp(*from.rotation, *to.rotation, t);
    if (out.translation) out.translation = Lerp(*from.translation, *to.translation, t);
    if (out.scale) out.scale = Lerp(*from.scale, *to.scale, t);
    return out;
}

}  // namespace

std::size_t Track::Add(Pose sent, std::uint64_t now_ms, std::uint64_t made_ms) {
    // Eased only between timed poses of the same skeleton, on in time.
    const bool timed = made_ms != 0 && !timed_.empty() && timed_.back().second.skeleton == sent.skeleton &&
                       made_ms > timed_.back().first;
    if (!timed) {
        ramps_.clear();
        if (made_ms == 0 || (!timed_.empty() && timed_.back().second.skeleton != sent.skeleton)) {
            sent_ms_.clear();
        }
    } else {
        const auto& [shown_ms, shown] = timed_.back();  // each bone as it is shown at shown_ms
        std::vector<std::uint16_t> in_sent;
        in_sent.reserve(sent.bones.size());
        for (BonePose& b : sent.bones) {
            in_sent.push_back(b.bone);
            const auto last = sent_ms_.find(b.bone);
            const BonePose* was = FindBone(shown, b.bone);
            const std::uint64_t gap = last != sent_ms_.end() && made_ms > last->second ? made_ms - last->second : 0;
            if (was == nullptr || gap <= kRampAfterMs ||
                !SlowStep(*was, b, static_cast<float>(gap) / 1000.0f)) {
                ramps_.erase(b.bone);  // a real move (or a first): as sent
                continue;
            }
            Ramp r{*was, b, shown_ms, std::min(gap, kRampMaxMs)};
            ramps_[b.bone] = r;
        }
        // Each eased bone (sent now or still on its way) at this pose's time.
        for (auto it = ramps_.begin(); it != ramps_.end();) {
            const Ramp& r = it->second;
            const float t = static_cast<float>(made_ms - r.start_ms) / static_cast<float>(r.span_ms);
            const BonePose at = t >= 1.0f ? r.to : Between(r.from, r.to, t);
            auto pos = std::lower_bound(sent.bones.begin(), sent.bones.end(), at.bone,
                                        [](const BonePose& b, std::uint16_t n) { return b.bone < n; });
            if (pos != sent.bones.end() && pos->bone == at.bone) {
                *pos = at;
            } else {
                sent.bones.insert(pos, at);
            }
            it = t >= 1.0f ? ramps_.erase(it) : std::next(it);
        }
        for (const std::uint16_t n : in_sent) sent_ms_[n] = made_ms;
    }
    if (!timed && made_ms != 0) {
        for (const BonePose& b : sent.bones) sent_ms_[b.bone] = made_ms;
    }
    std::vector<std::uint16_t> sent_bones;  // fix-players-choppy-0144: what came (eased bones count: they are set)
    sent_bones.reserve(sent.bones.size());
    for (const BonePose& b : sent.bones) sent_bones.push_back(b.bone);
    Push(Fill(std::move(sent)), now_ms, made_ms, &sent_bones);
    return ramps_.size();
}

Pose Track::Fill(Pose pose) const {
    if (!newest_ || newest_->skeleton != pose.skeleton) return pose;
    std::vector<BonePose> merged;
    merged.reserve(std::max(pose.bones.size(), newest_->bones.size()));
    std::size_t i = 0, j = 0;
    const auto& old = newest_->bones;
    while (i < pose.bones.size() || j < old.size()) {
        if (j == old.size() || (i < pose.bones.size() && pose.bones[i].bone <= old[j].bone)) {
            BonePose b = std::move(pose.bones[i++]);
            if (j < old.size() && b.bone == old[j].bone) {
                // A part this pose lacks keeps its last value (a still part
                // went whole earlier, StillPicker): never the puppet's own.
                const BonePose& o = old[j++];
                if (!b.rotation) b.rotation = o.rotation;
                if (!b.translation) b.translation = o.translation;
                if (!b.scale) b.scale = o.scale;
            }
            merged.push_back(std::move(b));
        } else {
            merged.push_back(old[j++]);
        }
    }
    pose.bones = std::move(merged);
    return pose;
}

int BonePicker::Change(const proto::PoseBone& then, const proto::PoseBone& now) {
    constexpr int kFar = 1 << 20;
    int most = 0;
    auto part = [&](const auto& a, const auto& b) {
        if (a.has_value() != b.has_value()) {
            most = kFar;
            return;
        }
        if (!a) return;
        for (std::size_t k = 0; k < a->size(); ++k) {
            most = std::max(most, std::abs(int{(*a)[k]} - int{(*b)[k]}));
        }
    };
    if (then.rotation.has_value() != now.rotation.has_value()) {
        most = kFar;
    } else if (then.rotation && *then.rotation != *now.rotation) {
        // pose-rot32: two u32s cannot be diffed part by part (the left-out part may differ): compare the unpacked
        // rotations (q and -q are one). Measured in the old s16 units (1/32767 of a part), so a rotation weighs against
        // translation and age in the pick order as before; one packing step is ~45 of them (> kBoneStep), so any
        // change of the packed rotation counts.
        const Quat a = UnpackRot32(*then.rotation), b = UnpackRot32(*now.rotation);
        float same = 0.0f, flipped = 0.0f;
        for (std::size_t k = 0; k < 4; ++k) {
            same = std::max(same, std::fabs(a[k] - b[k]));
            flipped = std::max(flipped, std::fabs(a[k] + b[k]));
        }
        most = std::max(most, static_cast<int>(std::min(same, flipped) * 32767.0f));
    }
    part(then.translation, now.translation);
    part(then.scale, now.scale);
    if (then.flags != now.flags) most = std::max(most, kBoneStep + 1);
    return most;
}

std::size_t WireBytes(const proto::PoseBone& bone) {
    return 4 + (bone.rotation ? 4 : 0) + (bone.translation ? 6 : 0) + (bone.scale ? 6 : 0);
}

std::size_t WireBytes(const proto::PlayerPose& pose) {
    std::size_t n = kPoseHeaderBytes;
    for (const proto::PoseBone& b : pose.bones) n += WireBytes(b);
    return n;
}

std::size_t ShareFor(std::size_t watchers) {
    const std::size_t w = std::max<std::size_t>(watchers, 1);
    return kPoseRelayBytes / ((w + 1) * w);
}

std::size_t BudgetFor(std::size_t watchers) {
    const std::size_t floor_ms = static_cast<std::size_t>(StreamPlan{kSendHz, kFloorSendBytes}.IntervalMs());
    return std::max(ShareFor(watchers), (kFloorSendBytes * 1000 + floor_ms - 1) / floor_ms);
}

StreamPlan PlanFor(std::size_t watchers) {
    const std::size_t share = ShareFor(watchers);  // bytes a second, our stream
    StreamPlan plan;
    if (share >= static_cast<std::size_t>(kFastHz) * kFullBodyBones * kPlanBoneBytes) {
        plan.hz = kFastHz;
    }
    plan.bytes = std::max(share * static_cast<std::size_t>(plan.IntervalMs()) / 1000, kFloorSendBytes);
    return plan;
}

std::vector<proto::PoseBone> BonePicker::Pick(std::uint32_t skeleton,
                                              const std::vector<proto::PoseBone>& full,
                                              std::uint64_t now_ms, std::size_t bytes,
                                              const std::vector<std::uint16_t>& going) {
    if (skeleton != skeleton_) {
        skeleton_ = skeleton;
        sent_.clear();
    }
    // Two tiers. Refresh: up to kRefreshBones of the bones unsent for
    // kBoneRefreshMs, oldest first, whatever they changed: a big limb motion
    // never starves them. Then the rest by the change in packed units plus a
    // unit per millisecond of age; a bone never sent before any change.
    // puppet-smooth-a-2: a bone that did not change (an aged still face or finger bone) goes in
    // the change tier only after every bone that changed: by age alone it outranked a slow limb
    // near its turning point, and still bones age together (sent together), so a clump of them
    // every kBoneRefreshMs pushed moving bones out of a pose or two (held, then a jump). The
    // refresh tier still gets every bone across within its bound.
    struct Wanted {
        std::int64_t priority;
        std::size_t index;
        bool changed = true;
    };
    std::vector<Wanted> wanted, aged;
    wanted.reserve(full.size());
    // Lean (fix-form-puppet-mirror-0144, SetLean): each bone as it would go, its unchanged translation / scale left out.
    std::vector<proto::PoseBone> slim;
    if (lean_) {
        // Whole again: at most kRefreshBones a pick, those whose last whole send is oldest past refresh_ms_ (all of a
        // body's bones go whole together at first: a clump of 20 B bones every refresh_ms_ would cap that send).
        std::vector<std::pair<std::uint64_t, std::uint16_t>> due;
        for (const proto::PoseBone& b : full) {
            const auto it = sent_.find(b.bone);
            if (it != sent_.end() && now_ms - std::min(now_ms, it->second.whole_ms) >= refresh_ms_) {
                due.emplace_back(it->second.whole_ms, b.bone);
            }
        }
        std::sort(due.begin(), due.end());
        if (due.size() > kRefreshBones) due.resize(kRefreshBones);
        slim = full;
        for (proto::PoseBone& b : slim) {
            const auto it = sent_.find(b.bone);
            if (it == sent_.end() || std::any_of(due.begin(), due.end(), [&](const auto& d) { return d.second == b.bone; })) {
                continue;
            }
            if (b.translation == it->second.bone.translation) b.translation.reset();
            if (b.scale == it->second.bone.scale) b.scale.reset();
        }
    }
    const std::vector<proto::PoseBone>& going_out = lean_ ? slim : full;
    for (std::size_t i = 0; i < full.size(); ++i) {
        if (std::binary_search(going.begin(), going.end(), full[i].bone)) {
            sent_[full[i].bone] = {full[i], now_ms, now_ms};  // whole in this pose already
            continue;
        }
        const auto it = sent_.find(full[i].bone);
        if (it == sent_.end()) {
            wanted.push_back({std::int64_t{1} << 40, i});
            continue;
        }
        const std::uint64_t age = now_ms - std::min(now_ms, it->second.ms);
        const int change = Change(it->second.bone, full[i]);
        const std::int64_t priority = change + static_cast<std::int64_t>(age);
        if (age >= refresh_ms_) {
            aged.push_back({static_cast<std::int64_t>(age), i});
            wanted.push_back({priority, i, change > kBoneStep});  // also in the change tier, below
        } else if (change > kBoneStep) {
            wanted.push_back({priority, i});
        }
    }
    const auto first = [](const Wanted& a, const Wanted& b) {
        if (a.changed != b.changed) return a.changed;
        return a.priority != b.priority ? a.priority > b.priority : a.index < b.index;
    };
    // puppet-budget: each tier takes bones in its order while their wire bytes fit; one that
    // does not fit is passed over for a smaller one after it.
    std::vector<bool> taken(full.size(), false);
    std::vector<Wanted> picked;
    const auto take = [&](std::vector<Wanted>& tier, std::size_t most) {
        std::sort(tier.begin(), tier.end(), first);
        std::size_t n = 0;
        for (const Wanted& w : tier) {
            if (n == most) break;
            if (taken[w.index]) continue;
            const std::size_t cost = WireBytes(going_out[w.index]);
            if (cost > bytes) continue;
            bytes -= cost;
            taken[w.index] = true;
            picked.push_back(w);
            ++n;
        }
    };
    take(aged, kRefreshBones);
    take(wanted, SIZE_MAX);
    last_changed_ = last_left_out_ = 0;
    for (const Wanted& w : wanted) {
        if (!w.changed) continue;
        ++last_changed_;
        if (!taken[w.index]) ++last_left_out_;
    }
    wanted = std::move(picked);
    std::sort(wanted.begin(), wanted.end(),
              [](const Wanted& a, const Wanted& b) { return a.index < b.index; });
    std::vector<proto::PoseBone> out;
    out.reserve(wanted.size());
    for (const Wanted& w : wanted) {
        out.push_back(going_out[w.index]);
        Sent& sent = sent_[full[w.index].bone];
        const bool whole = going_out[w.index] == full[w.index];
        sent = {full[w.index], now_ms, whole ? now_ms : sent.whole_ms};
    }
    // Bones that stopped moving on our side are no longer in `full`: forget them.
    std::erase_if(sent_, [&](const auto& kv) {
        return !std::binary_search(full.begin(), full.end(), kv.second.bone,
                                   [](const proto::PoseBone& a, const proto::PoseBone& b) {
                                       return a.bone < b.bone;
                                   });
    });
    return out;
}

std::vector<proto::PoseBone> StillPicker::Pick(std::uint32_t skeleton, const std::vector<proto::PoseBone>& all,
                                               std::uint64_t now_ms, std::size_t budget, std::size_t bytes) {
    if (skeleton != skeleton_) {
        skeleton_ = skeleton;
        sent_ms_.clear();
    }
    struct Wanted {
        std::uint64_t age;
        std::size_t index;
    };
    std::vector<Wanted> wanted;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto it = sent_ms_.find(all[i].bone);
        if (it == sent_ms_.end()) {
            wanted.push_back({~std::uint64_t{0}, i});  // never sent: first, in bone order
        } else if (now_ms - std::min(now_ms, it->second) >= kStillRefreshMs) {
            wanted.push_back({now_ms - it->second, i});
        }
    }
    std::sort(wanted.begin(), wanted.end(),
              [](const Wanted& a, const Wanted& b) { return a.age != b.age ? a.age > b.age : a.index < b.index; });
    std::size_t n = 0;
    for (std::size_t k = 0; k < wanted.size() && n < budget; ++k) {
        const std::size_t cost = WireBytes(all[wanted[k].index]);
        if (cost > bytes) continue;
        bytes -= cost;
        wanted[n++] = wanted[k];
    }
    wanted.resize(n);
    std::sort(wanted.begin(), wanted.end(), [](const Wanted& a, const Wanted& b) { return a.index < b.index; });
    std::vector<proto::PoseBone> out;
    out.reserve(wanted.size());
    for (const Wanted& w : wanted) {
        out.push_back(all[w.index]);
        sent_ms_[all[w.index].bone] = now_ms;
    }
    return out;
}

std::vector<proto::PoseBone> MergeBones(const std::vector<proto::PoseBone>& moving,
                                        const std::vector<proto::PoseBone>& whole) {
    std::vector<proto::PoseBone> out;
    out.reserve(moving.size() + whole.size());
    std::size_t i = 0, j = 0;
    while (i < moving.size() || j < whole.size()) {
        if (j < whole.size() && (i == moving.size() || whole[j].bone <= moving[i].bone)) {
            if (i < moving.size() && moving[i].bone == whole[j].bone) ++i;
            out.push_back(whole[j++]);
        } else {
            out.push_back(moving[i++]);
        }
    }
    return out;
}

bool Track::SentIn(std::size_t i, std::uint16_t bone) const {
    if (i >= timed_sent_.size() || !timed_sent_[i]) return true;
    return std::binary_search(timed_sent_[i]->begin(), timed_sent_[i]->end(), bone);
}

// fix-players-choppy-0144: `out` is the blend of timed_[i] and timed_[i + 1] at `show`. A bone one of the two did
// not carry (Fill's held copy) is taken from the nearest poses on either side that did, at `show`: its own samples,
// blended over their own interval, instead of held for 2-4 intervals and then jumped. With no such pose yet on the
// later side (it comes within the show delay, mostly) it stays as blended.
void Track::SpanBones(Pose& out, std::uint64_t show, std::uint64_t delay_ms, std::size_t i) const {
    if (i + 1 >= timed_.size()) return;
    for (BonePose& x : out.bones) {
        if (SentIn(i, x.bone) && SentIn(i + 1, x.bone)) continue;
        std::optional<std::size_t> before;
        for (std::size_t j = i + 1; j-- > 0;) {
            if (SentIn(j, x.bone)) {
                before = j;
                break;
            }
        }
        std::optional<std::size_t> after;
        for (std::size_t j = i + 1; j < timed_.size(); ++j) {
            if (SentIn(j, x.bone)) {
                after = j;
                break;
            }
        }
        if (!before || *before > i) continue;
        if (!after) continue;  // its next send not here yet: as blended (the show delay covers it, mostly)
        if (*after <= i) continue;
        const BonePose* a = FindBone(timed_[*before].second, x.bone);
        const BonePose* b = FindBone(timed_[*after].second, x.bone);
        if (a == nullptr || b == nullptr || !SameParts(*a, *b)) continue;
        const std::uint64_t from = timed_[*before].first;
        const std::uint64_t to = timed_[*after].first;
        if (to <= from || show < from) continue;
        // Longer than the delay: `after` came once `show` was well past `before` (a limb at rest that starts to move in
        // a small session), and the span would jump to its middle at once: as blended, over the last interval.
        if (to - from > delay_ms) continue;
        const float t = std::min(1.0f, static_cast<float>(show - from) / static_cast<float>(to - from));
        BonePose y = Between(*a, *b, t);
        y.flags = t < 0.5f ? a->flags : b->flags;
        x = y;
    }
}

std::optional<Pose> Track::At(std::uint64_t now_ms, std::uint64_t delay_ms) const {
    if (!timed_.empty()) {
        const std::uint64_t show = now_ms - std::min(now_ms, delay_ms);
        if (show <= timed_.front().first) return timed_.front().second;
        for (std::size_t i = 0; i + 1 < timed_.size(); ++i) {
            const auto& [a_ms, a] = timed_[i];
            const auto& [b_ms, b] = timed_[i + 1];
            if (show < b_ms) {
                Pose out = Blend(a, b, static_cast<float>(show - a_ms) / static_cast<float>(b_ms - a_ms));
                SpanBones(out, show, delay_ms, i);
                return out;
            }
        }
        return timed_.back().second;  // past the newest: held (as presence holds the place)
    }
    if (!newest_) {
        return std::nullopt;
    }
    if (!older_ || newest_ms_ <= older_ms_) {
        return newest_;
    }
    // older shows at newest_ms, newest one interval later.
    const float span = static_cast<float>(newest_ms_ - older_ms_);
    const float t = static_cast<float>(now_ms - std::min(now_ms, newest_ms_)) / span;
    if (t >= 1.0f) {
        return newest_;
    }
    return Blend(*older_, *newest_, t);
}

std::optional<float> Evenness::Step(const Pose& shown, std::uint64_t now_ms, int* moving) {
    if (start_ms_ == 0 || now_ms < start_ms_) start_ms_ = now_ms;
    const std::uint64_t dt = last_ms_ != 0 && now_ms > last_ms_ ? now_ms - last_ms_ : 0;
    // carry-smooth-0121 (b): a gap of kEvenGapMs or more is no frame step: the puppet was not written meanwhile (carried:
    // AsShown, its AS shows the carried pose; its poses stopped; out of view). Compared across it, every bone held before
    // the gap counted as a jump at once (rc11 B 8392 'raw 6.13, jumps 33.2/s' = ~141 bones in one step after a carry).
    // It starts again, as a puppet coming into view does.
    if (last_ && SameBones(*last_, shown) && dt > 0 && dt < kEvenGapMs) {
        held_.resize(shown.bones.size(), static_cast<std::uint8_t>(kNotMoved));
        float change = 0.0f;
        for (std::size_t i = 0; i < shown.bones.size(); ++i) {
            const auto& a = shown.bones[i].rotation;
            const auto& b = last_->bones[i].rotation;
            if (a && b) {
                // The turn from the chord |a - b| (b on a's side): acos of the dot product reads
                // every turn under ~0.7 mrad as 0 in float, a moving bone as a held one.
                const float sign = (*a)[0] * (*b)[0] + (*a)[1] * (*b)[1] + (*a)[2] * (*b)[2] + (*a)[3] * (*b)[3] < 0.0f
                                       ? -1.0f
                                       : 1.0f;
                float chord = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    const float d = (*a)[k] - sign * (*b)[k];
                    chord += d * d;
                }
                const float c = std::sqrt(chord);
                const float turn = 4.0f * std::asin(std::min(c / 2.0f, 1.0f));
                change += turn;
                const bool same = c < kHeldChord;  // a held copy (Fill), to float rounding of its blend
                // Only a bone that moved, was held, then moved: the first move after a (re)start
                // (a puppet coming into view) is not a stair-step.
                if (!same && held_[i] != kNotMoved && held_[i] >= kJumpHeldFrames && turn > kJumpRad) ++jumps_;
                if (!same) {
                    held_[i] = 0;
                } else if (held_[i] != kNotMoved) {
                    held_[i] = static_cast<std::uint8_t>(std::min(held_[i] + 1, kNotMoved - 1));
                }
            }
        }
        const float rate = change / static_cast<float>(dt);
        if (change > kEvenMovingRad && last_change_ > kEvenMovingRad) {
            sum_ += std::fabs(1.0f - rate / last_rate_);
            raw_sum_ += std::fabs(1.0f - change / last_change_);
            ++moving_;
        }
        last_change_ = change;
        last_rate_ = rate;
    } else {
        last_change_ = 0.0f;
        last_rate_ = 0.0f;
        held_.assign(shown.bones.size(), static_cast<std::uint8_t>(kNotMoved));
    }
    last_ = shown;
    last_ms_ = now_ms;
    if (now_ms - start_ms_ < kEvenReportMs) return std::nullopt;
    const float seconds = static_cast<float>(now_ms - start_ms_) / 1000.0f;
    report_.uneven = moving_ ? sum_ / static_cast<float>(moving_) : 0.0f;
    report_.raw = moving_ ? raw_sum_ / static_cast<float>(moving_) : 0.0f;
    report_.moving = moving_;
    report_.jumps_per_s = static_cast<float>(jumps_) / seconds;
    if (moving != nullptr) *moving = moving_;
    sum_ = 0.0f;
    raw_sum_ = 0.0f;
    moving_ = 0;
    jumps_ = 0;
    start_ms_ = now_ms;
    return report_.uneven;
}

// ------------------------------------------------------------------ the game side

namespace {

template <typename T>
bool ReadValue(CoopPuppet::Guest& guest, std::uint64_t at, T& out) {
    return at != 0 && guest.Read(at, &out, sizeof(T));
}

struct LocalMtx {
    std::uint32_t flags;
    std::uint32_t unused[3];
    float scale[4];
    float rows[12];  // three rows of 4, the 4th of each 0
    float translation[4];
};
static_assert(sizeof(LocalMtx) == addr::kLocalStride);

Rows RowsOf(const LocalMtx& b) {
    return {b.rows[0], b.rows[1], b.rows[2], b.rows[4], b.rows[5],
            b.rows[6], b.rows[8], b.rows[9], b.rows[10]};
}

struct Skeleton {
    std::uint64_t object = 0;  // the skeleton object (the world build's x0)
    std::uint64_t local = 0;
    std::uint32_t count = 0;
    std::string model;  // "Player_Child", "Player_Adult"
    std::uint64_t resource = 0;  // its FMDL
    std::uint32_t id = 0;        // LayoutSkeletonId
};

// fix-playable-npc-carry-0152: a hash of every bone's parent and rest place, read from the model file's bone table
// (the same bytes in both games). 0: not a character's body, or the table is not all there.
std::uint32_t LayoutOf(CoopPuppet::Guest& guest, const Skeleton& s) {
    constexpr std::uint64_t kFmdlSkeleton = 0x18, kFsklBones = 0x10, kFsklCount = 0x38;
    constexpr std::size_t kBoneStride = 0x58, kBoneParent = 0x22, kBoneRest = 0x4c;
    const bool child = s.model == "Player_Child", adult = s.model == "Player_Adult";
    if ((!child && !adult) || s.count == (child ? kLinkChildBones : kLinkAdultBones)) return 0;
    std::uint64_t fskl = 0, bones = 0;
    std::uint16_t count = 0;
    char magic[4]{};
    if (!ReadValue(guest, s.resource + kFmdlSkeleton, fskl) || !guest.Read(fskl, magic, sizeof(magic)) ||
        std::memcmp(magic, "FSKL", 4) != 0 || !ReadValue(guest, fskl + kFsklBones, bones) ||
        !ReadValue(guest, fskl + kFsklCount, count) || count != s.count) {
        return 0;
    }
    // The hash is asked for several times a frame for each character's body: kept per model file. The parent and rest
    // place of a few bones are compared too, so another model loaded at a freed one's address is hashed anew.
    struct Known {
        std::uint64_t resource = 0, bones = 0;
        std::array<std::array<std::uint8_t, kBoneStride>, 4> sample{};
        std::uint32_t count = 0, hash = 0;
    };
    static std::mutex mutex;
    static std::array<Known, 32> known;  // 16 players: a puppet and a real Player are of one model file
    static std::size_t next = 0;
    Known now{s.resource, bones, {}, count, 0};
    for (std::size_t k = 0; k < now.sample.size(); ++k) {
        const std::size_t bone = (count - 1u) * (k + 1) / now.sample.size();
        std::array<std::uint8_t, kBoneStride> entry{};
        if (!guest.Read(bones + kBoneStride * bone, entry.data(), entry.size())) return 0;
        std::copy_n(entry.begin() + kBoneParent, 2, now.sample[k].begin());
        std::copy_n(entry.begin() + kBoneRest, 12, now.sample[k].begin() + 2);
    }
    {
        std::lock_guard lock(mutex);
        for (const Known& k : known) {
            if (k.hash != 0 && k.resource == now.resource && k.bones == now.bones && k.count == now.count &&
                k.sample == now.sample) {
                return k.hash;
            }
        }
    }
    std::vector<std::uint8_t> table(kBoneStride * count);
    if (!guest.Read(bones, table.data(), table.size())) return 0;
    std::uint32_t hash = 2166136261u;
    const auto add = [&](std::size_t at, std::size_t n) {
        for (std::size_t k = 0; k < n; ++k) hash = (hash ^ table[at + k]) * 16777619u;
    };
    for (std::size_t i = 0; i < count; ++i) {
        add(i * kBoneStride + kBoneParent, 2);
        add(i * kBoneStride + kBoneRest, 12);
    }
    now.hash = hash != 0 ? hash : 1;
    std::lock_guard lock(mutex);
    known[next] = now;
    next = (next + 1) % known.size();
    return now.hash;
}

// Actor -> its skeleton's local transform array, checking the model is one.
std::optional<Skeleton> FindSkeleton(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t at = actor;
    std::uint64_t holder = 0;  // the struct the model object sits in
    for (std::size_t i = 0; i < addr::kSkeletonPath.size(); ++i) {
        if (i + 1 == addr::kSkeletonPath.size()) holder = at;
        if (!ReadValue(guest, at + addr::kSkeletonPath[i], at) || at == 0) {
            return std::nullopt;
        }
    }
    std::uint64_t resource = 0;
    char magic[4]{};
    if (!ReadValue(guest, holder + addr::kModelResource, resource) ||
        !guest.Read(resource, magic, sizeof(magic)) || std::memcmp(magic, "FMDL", 4) != 0) {
        return std::nullopt;
    }
    Skeleton s;
    s.object = at;
    s.resource = resource;
    std::uint16_t count = 0;
    if (!ReadValue(guest, at + addr::kBoneCount, count) ||
        !ReadValue(guest, at + addr::kLocalArray, s.local) || s.local == 0 || count == 0 ||
        count > kMaxSkeletonBones) {
        return std::nullopt;
    }
    s.count = count;
    std::uint64_t name = 0;
    std::uint16_t length = 0;
    char text[64]{};
    if (ReadValue(guest, resource + addr::kModelName, name) && ReadValue(guest, name, length) &&
        length > 0 && length < sizeof(text) && guest.Read(name + 2, text, length)) {
        s.model.assign(text, length);
    }
    s.id = LayoutSkeletonId(s.count, s.model, LayoutOf(guest, s));
    return s;
}

}  // namespace

std::optional<std::string> ModelNameOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    if (actor == 0) {
        return std::nullopt;
    }
    const auto s = FindSkeleton(guest, actor);
    if (!s || s->model.empty()) {
        return std::nullopt;
    }
    return s->model;
}

std::optional<BoneTable> BoneTableOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    constexpr std::uint64_t kFmdlSkeleton = 0x18, kFsklBones = 0x10, kFsklCount = 0x38, kBoneStride = 0x58,
                            kBoneParent = 0x22;
    const auto s = actor != 0 ? FindSkeleton(guest, actor) : std::nullopt;
    if (!s) {
        return std::nullopt;
    }
    std::uint64_t fskl = 0, bones = 0;
    std::uint16_t count = 0;
    char magic[4]{};
    if (!ReadValue(guest, s->resource + kFmdlSkeleton, fskl) || !guest.Read(fskl, magic, sizeof(magic)) ||
        std::memcmp(magic, "FSKL", 4) != 0 || !ReadValue(guest, fskl + kFsklBones, bones) ||
        !ReadValue(guest, fskl + kFsklCount, count) || count != s->count) {
        return std::nullopt;
    }
    BoneTable t;
    t.skeleton = s->id;
    t.names.reserve(count);
    t.parents.reserve(count);
    for (std::uint16_t k = 0; k < count; ++k) {
        const std::uint64_t b = bones + kBoneStride * k;
        std::uint64_t name = 0;
        std::uint16_t length = 0, parent = 0;
        char text[64]{};
        if (!ReadValue(guest, b, name) || !ReadValue(guest, name, length) || length == 0 || length >= sizeof(text) ||
            !guest.Read(name + 2, text, length) || !ReadValue(guest, b + kBoneParent, parent)) {
            return std::nullopt;
        }
        t.names.emplace_back(text, length);
        t.parents.push_back(parent == 0xffff ? -1 : static_cast<int>(parent));
    }
    return t;
}

std::optional<Vec3> BoneFinder::Place(CoopPuppet::Guest& guest, std::uint64_t actor, std::string_view name) {
    const auto s = actor != 0 ? FindSkeleton(guest, actor) : std::nullopt;
    if (!s) {
        return std::nullopt;
    }
    if (s->object != object_ || s->resource != resource_ || name != name_) {
        const auto table = BoneTableOf(guest, actor);
        if (!table) {
            return std::nullopt;  // (not all there yet: looked for again)
        }
        object_ = s->object;
        resource_ = s->resource;
        name_ = std::string(name);
        chain_.clear();
        const auto found = std::find(table->names.begin(), table->names.end(), name_);
        int at = found == table->names.end() ? -1 : static_cast<int>(found - table->names.begin());
        while (at >= 0 && chain_.size() < table->names.size()) {
            chain_.push_back(static_cast<std::uint16_t>(at));
            at = table->parents[static_cast<std::size_t>(at)];
        }
        std::reverse(chain_.begin(), chain_.end());
    }
    Vec3 at{};
    Rows turn{};
    if (chain_.empty() || !guest.Read(actor + CoopPuppet::addr::kActorPosition, at.data(), 12) ||
        !guest.Read(actor + CoopPuppet::addr::kActorRotation, turn.data(), 36)) {
        return std::nullopt;
    }
    for (const std::uint16_t bone : chain_) {
        LocalMtx m{};
        if (!guest.Read(s->local + std::uint64_t{bone} * sizeof(LocalMtx), &m, sizeof m)) {
            return std::nullopt;
        }
        const Rows r = RowsOf(m);
        Rows next{};
        for (std::size_t i = 0; i < 3; ++i) {
            for (std::size_t j = 0; j < 3; ++j) {
                at[i] += turn[3 * i + j] * m.translation[j];
                for (std::size_t k = 0; k < 3; ++k) {
                    next[3 * i + j] += turn[3 * i + k] * r[3 * k + j];
                }
                next[3 * i + j] *= m.scale[j];
            }
        }
        turn = next;
    }
    return std::isfinite(at[0]) && std::isfinite(at[1]) && std::isfinite(at[2]) ? std::optional<Vec3>(at)
                                                                               : std::nullopt;
}

// The local player's actor, as coop::host::PlayerReader finds it (addresses.hpp).
std::uint64_t FindPlayer(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    std::uint64_t scene = 0, table = 0, array = 0, manager = 0, must = 0;
    std::uint32_t count = 0;
    if (!ReadValue(guest, main_base + 0x4e97648, scene) || !ReadValue(guest, scene + 0x1f0, table) ||
        !ReadValue(guest, table + 0x50, count) || count < 0x10 ||
        !ReadValue(guest, table + 0x58, array) || !ReadValue(guest, array + 0x78, manager) ||
        !ReadValue(guest, manager + 0x30, must) || must == 0) {
        return 0;
    }
    for (const std::uint64_t link_at : {0x40, 0x50}) {
        std::uint64_t link = 0, holder = 0, actor = 0;
        std::uint32_t id = 0, holder_id = 0, state = 0;
        if (ReadValue(guest, manager + link_at, link) && ReadValue(guest, link + 0x10, id) &&
            id != 0xffffffffu && ReadValue(guest, link + 0x8, holder) &&
            ReadValue(guest, holder + 0x48, holder_id) && holder_id == id &&
            ReadValue(guest, holder + 0x40, actor) && ReadValue(guest, actor + 0x2c, state) &&
            state == 4) {
            return actor;
        }
    }
    return 0;
}

bool CopySkeleton(CoopPuppet::Guest& guest, std::uint64_t from, std::uint64_t to,
                  std::string* note) {
    const auto a = FindSkeleton(guest, from);
    const auto b = FindSkeleton(guest, to);
    if (!a || !b) {
        if (note) *note = !a ? "no skeleton on the source" : "no skeleton on the target";
        return false;
    }
    if (note) {
        *note = a->model + " " + std::to_string(a->count) + " bones -> " + b->model + " " +
                std::to_string(b->count) + " bones";
    }
    if (a->count != b->count) return false;
    std::vector<LocalMtx> bones(a->count);
    const std::size_t size = bones.size() * sizeof(LocalMtx);
    if (!guest.Read(a->local, bones.data(), size)) return false;
    for (const LocalMtx& m : bones) {
        if (!std::isfinite(m.rows[0]) || !std::isfinite(m.translation[0])) return false;
    }
    return guest.Write(b->local, bones.data(), size);
}

namespace {

bool Moved(const float* a, const float* b, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        if (std::fabs(a[i] - b[i]) > kMoved) return true;
    }
    return false;
}

struct Written {
    std::uint64_t actor = 0;
    std::uint64_t local = 0;
    std::uint16_t bone = 0;
    float rows[12]{};
};

// anim-sync P4: one posed bone as the world build's wrap writes it into the skeleton's locals (the parts the pose has;
// the flag bits always, as WritePose writes them: the calc skips rotation/translation/scale by those bits).
struct PosedBone {
    std::uint16_t index = 0;
    std::uint32_t flag_bits = 0;  // already shifted (kFlagShift)
    bool rotation = false, translation = false, scale = false;
    float rows[9]{};
    float t[3]{};
    float s[3]{};
    Rows Turn() const {
        Rows r{};
        std::copy_n(rows, 9, r.data());
        return r;
    }
};
// One skeleton's prepared write: the object (the wrap's x0), and the local array + bone count it was prepared from.
struct SnapTarget {
    std::uint64_t object = 0, local = 0, actor = 0;
    std::uint32_t count = 0;
    std::uint8_t number = 0;  // whose pose (0: the debug puppet)
    bool copy = false;        // a copy of another body (WriteCopies), not a puppet or piece
    std::string model;
    std::vector<PosedBone> bones;
    float weight = 1.0f;  // under 1: mixed with what the actor's own animation wrote (StageBody)
};
// What PublishPoses hands the game threads: immutable once published; built[i] set by the wrap that wrote targets[i].
struct Snapshot {
    std::uint64_t made_ms = 0;
    std::vector<SnapTarget> targets;
    std::unique_ptr<std::atomic<std::uint8_t>[]> built;
};
SnapshotRcu<Snapshot> g_snapshots;  // published by PublishPoses, read by the wraps (ApplyAtWorldBuild); coop_pose.h
std::atomic<bool> g_world_wrap{false};

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

// Everything but the lock, so ResetForTests can put it all back to a fresh start at once.
struct StateData {
    std::function<void(const std::string&)> log;
    bool debug = false;
    bool no_as = false;
    std::string local_model;  // our skeleton's model, for the debug line
    // The local skeleton: the first read and which parts have moved since.
    std::vector<LocalMtx> first;
    std::uint32_t first_id = 0;  // the skeleton `first` was read from
    std::vector<std::uint8_t> moving;  // pose_part bits, sticky
    // Local pose, from the calc thread, for the network thread.
    std::optional<Pose> outbox;
    // The pieces in our hands (kPieceSlots), every bone each: the slingshot's
    // band and seed, the bow's string.
    std::vector<Pose> pieces_outbox;
    std::uint32_t outbox_serial = 0;
    std::uint32_t sent_serial = 0;
    std::uint64_t last_send_ms = 0;
    std::uint32_t sequence = 0;
    std::size_t last_size = 0;
    // Each piece skeleton's bones within its share of the send (puppet-budget): a changed bone
    // goes at once, an unchanged one again after kPieceRefreshMs. `out_ms`: last seen in a hand.
    struct PieceSent {
        BonePicker picker{kPieceRefreshMs};
        std::uint64_t out_ms = 0;
    };
    std::map<std::uint32_t, PieceSent> pieces_sent;
    std::size_t piece_turn = 0;
    // Row 316: our own Npc_Navi (CoopFairy::FindActor, again every kNaviSearchMs while not found).
    std::uint64_t navi = 0, navi_search_ms = 0;
    bool navi_searched = false;
    unsigned navi_written = 0;
    // navi-pose-budget: her pose (NaviSkeletonId), apart from the held pieces: she goes after Link's
    // body, in what his moving bones leave, and at least every kNaviMinGapMs in a small slot
    // (TakeOutgoing). Her picker is pieces_sent[her id].
    std::optional<Pose> navi_outbox;
    std::uint64_t navi_sent_ms = 0;  // her last pose sent
    unsigned navi_sent_n = 0;
    // anim-sync-all P1: our sources by kind (SetSources), each read whole with Link's skeleton (one per skeleton id,
    // B2), and one picker per skeleton id (B1: a shared picker starts over at each turn, BonePicker::Pick).
    std::array<std::vector<std::uint64_t>, kSourceKinds> sources;
    std::vector<Pose> copies_outbox;
    // fix-form-puppet-mirror-0144: which of copies_outbox is our form's body (SourceKind::form), its model, and its
    // sender proof line's window (kFormProofMs: the send that left most changed bones out).
    std::optional<std::size_t> form_copy;
    std::string form_model;
    // fix-hookshot-chain-puppet-0144: which of copies_outbox is our newest live hookshot chain (SourceKind::shot), the
    // lead copy when no form is (TakeOutgoing, kShotBodyQuarters).
    std::optional<std::size_t> shot_copy;
    struct FormProof {
        std::string model;
        std::uint64_t since_ms = 0;
        std::uint64_t last_ms = 0;  // its last send (a form back after a gap starts a new window)
        std::size_t bones = 0, changed = 0, left_out = 0, cap = 0;
        bool any = false;
    } form_proof;
    // Receiver: each copy's shown pose, how even (Evenness), and when its line was last said (kFormProofMs).
    std::map<std::uint64_t, Evenness> copy_even;
    std::map<std::uint64_t, std::uint64_t> copy_even_said_ms;
    struct CopySent {
        BonePicker picker{kBoneRefreshMs};
        std::uint64_t out_ms = 0;
    };
    std::map<std::uint32_t, CopySent> copies_sent;
    // Receiver: the copy WriteCopies chose for each actor (its player and skeleton id), and since when each
    // player's track of an id has come while a copy waits for it (B3, kCopyWholeMs). Key: number << 32 | id.
    struct CopyDrive {
        std::uint8_t number = 0;
        std::uint32_t skeleton = 0;
    };
    std::map<std::uint64_t, CopyDrive> copy_targets;
    std::map<std::uint64_t, std::uint64_t> copy_since_ms;
    // N5 proof (review-fix-anim-sync-p1 item 1): a copy whose skeleton id differs from the source's gets no track,
    // so nothing is written and, without these, nothing told it apart from 'no horse sent'. The sender logs each
    // source's model + id once (sources_logged: actor -> id); the receiver logs each chosen copy's model + id and
    // whether its player has a fresh track of that id, again when that changes (copies_logged, by actor).
    std::map<std::uint64_t, std::uint32_t> sources_logged;
    struct CopyLogged {
        std::uint8_t number = 0;
        std::uint32_t skeleton = 0;
        bool matched = false;
    };
    std::map<std::uint64_t, CopyLogged> copies_logged;
    unsigned copies_sent_n = 0, copies_written = 0, copies_waiting = 0, copies_kept = 0, copies_overwritten = 0;
    unsigned copies_unmatched = 0;  // chosen copies with no fresh track of their id (an older game, none sent, or N5)
    std::size_t copies_bones = 0;  // B4: our copies' bones in the newest send that carried one
    // Which of Link's moving bones go in the next pose (what plan.bytes leaves them).
    BonePicker picker;
    // Every bone whole (StillPicker), from the same read as outbox.
    std::optional<Pose> still_outbox;
    StillPicker still_picker;
    // puppet-smooth: our stream's rate and byte budget, by who watches it (PlanFor).
    StreamPlan plan;
    std::size_t last_bones = 0, last_bytes = 0;  // our newest send: Link's bones, every pose's bytes
    // Received, per player 1 to kMaxPlayers, one track per skeleton: Link's
    // body and each held piece arrive as poses of their own skeleton.
    std::array<std::map<std::uint32_t, Track>, std::size_t{proto::kMaxPlayers} + 1> tracks;
    // Phase 3 of design-ocarina-songs-heard: per player and skeleton, when each bone was last in a received pose.
    std::array<std::map<std::uint32_t, std::vector<std::uint64_t>>, std::size_t{proto::kMaxPlayers} + 1> heard;
    // design-sync-smoothness-0152 P2: each skeleton's newest PLAYER_POSE taken (order-free: a late one is not).
    std::array<std::map<std::uint32_t, proto::SampleTime>, std::size_t{proto::kMaxPlayers} + 1> newest_pose;
    // What was last written to each puppet, to see whether the game keeps it.
    std::vector<Written> written_last;
    // puppet-anim: when each player's body pose was last written on its
    // puppet (Writes).
    std::array<std::uint64_t, std::size_t{proto::kMaxPlayers} + 1> body_written_ms{};
    // fix-playable-npc-carry-0152 (NoteBodies): when each player's fresh poses last were of their character body's
    // skeleton, and what was last said of it (0 nothing, 1 fits, 2 not).
    std::array<std::uint64_t, std::size_t{proto::kMaxPlayers} + 1> fits_ms{};
    std::array<std::uint8_t, std::size_t{proto::kMaxPlayers} + 1> fits_said{};
    // Counters for the debug line.
    std::uint64_t log_ms = 0;
    // jitter-3: server ms minus our steady ms (from the client, at each Send):
    // a received pose's sample time on our clock. And the frame our outbox
    // pose was read on, so it is stamped with that frame's time.
    std::optional<std::int64_t> offset_ms;
    std::uint64_t outbox_ms = 0;
    std::map<std::uint8_t, Evenness> evenness;  // the puppets' shown body pose
    unsigned sent = 0, received = 0, written = 0, refused = 0, kept = 0, overwritten = 0;
    unsigned late = 0;  // design-sync-smoothness-0152 P2: PLAYER_POSEs older than their skeleton's newest (not taken)
    unsigned pieces_sent_n = 0, pieces_written = 0;
    // carry-fable-5 (TakeWritesOf): the one watched actor and its counts.
    std::uint64_t watch_actor = 0;
    ActorWrites watch;
    // anim-sync P4 (AtWorldBuild): the frame's prepared writes (WritePose), one per skeleton object; the snapshots
    // published before and not freed yet (a wrap was inside); per actor, frames published and built from them this
    // second; actors whose 'not built' line was said (once each).
    std::vector<SnapTarget> staged;
    bool retired_said = false;   // (the replaced snapshots themselves: g_snapshots)
    struct BuiltCount {
        unsigned published = 0, built = 0;
        std::uint8_t number = 0;
        bool copy = false;
        std::string model;
    };
    std::map<std::uint64_t, BuiltCount> built_counts;
    std::set<std::uint64_t> not_built_said;
    std::uint64_t built_ms = 0;
};
struct State : public StateData {
    std::mutex mutex;
};

// What was last written: kept for this many actors (puppets and pieces).
constexpr std::size_t kWrittenKeep = 32;

State& S() {
    static State state;
    return state;
}

void Say(State& s, const std::string& text) {
    if (s.log) s.log("pose: " + text);
}

// Calc thread, under the lock: the local skeleton as a pose of its moving bones.
std::optional<Pose> ReadLocal(State& s, CoopPuppet::Guest& guest, std::uint64_t actor) {
    const auto skel = FindSkeleton(guest, actor);
    if (!skel) return std::nullopt;
    std::vector<LocalMtx> bones(skel->count);
    if (!guest.Read(skel->local, bones.data(), bones.size() * sizeof(LocalMtx))) {
        return std::nullopt;
    }
    for (const LocalMtx& b : bones) {
        if (!std::isfinite(b.rows[0]) || !std::isfinite(b.translation[0])) return std::nullopt;
    }
    if (s.first.size() != bones.size() || s.first_id != skel->id) {  // a new skeleton (age, character)
        s.first = bones;
        s.first_id = skel->id;
        s.moving.assign(bones.size(), 0);
    }
    Pose pose;
    pose.skeleton = skel->id;
    s.local_model = skel->model;
    // fix-playable-npc-carry-0152: a bone past the wire's kMaxPoseBones does not go, nor a part past PackUnit's +-4
    // (a few characters have one): either stays as the other game's own animation has it, never clamped.
    const std::size_t sent = std::min(bones.size(), kMaxBones);
    const auto packs = [](const float* v) {
        return std::fabs(v[0]) < 4.0f && std::fabs(v[1]) < 4.0f && std::fabs(v[2]) < 4.0f;
    };
    Pose whole;
    whole.skeleton = pose.skeleton;
    whole.bones.reserve(sent);
    for (std::size_t i = 0; i < sent; ++i) {
        const LocalMtx& b = bones[i];
        BonePose out;
        out.bone = static_cast<std::uint16_t>(i);
        out.flags = static_cast<std::uint8_t>((b.flags & addr::kFlagMask) >> addr::kFlagShift);
        out.rotation = RowsToQuat(RowsOf(b));
        if (packs(b.translation)) out.translation = Vec3{b.translation[0], b.translation[1], b.translation[2]};
        if (packs(b.scale)) out.scale = Vec3{b.scale[0], b.scale[1], b.scale[2]};
        whole.bones.push_back(out);
    }
    s.still_outbox = std::move(whole);
    for (std::size_t i = 0; i < sent; ++i) {
        const LocalMtx& b = bones[i];
        const LocalMtx& f = s.first[i];
        std::uint8_t& m = s.moving[i];
        if (Moved(b.rows, f.rows, 12) || (b.flags & addr::kFlagMask) != (f.flags & addr::kFlagMask)) {
            m |= proto::pose_part::rotation;
        }
        if (Moved(b.translation, f.translation, 3)) m |= proto::pose_part::translation;
        if (Moved(b.scale, f.scale, 3)) m |= proto::pose_part::scale;
        if (m == 0) continue;
        BonePose out;
        out.bone = static_cast<std::uint16_t>(i);
        out.flags = static_cast<std::uint8_t>((b.flags & addr::kFlagMask) >> addr::kFlagShift);
        if (m & proto::pose_part::rotation) out.rotation = RowsToQuat(RowsOf(b));
        if ((m & proto::pose_part::translation) && packs(b.translation)) {
            out.translation = Vec3{b.translation[0], b.translation[1], b.translation[2]};
        }
        if ((m & proto::pose_part::scale) && packs(b.scale)) out.scale = Vec3{b.scale[0], b.scale[1], b.scale[2]};
        pose.bones.push_back(out);
    }
    return pose;
}

// design-pose-rot32 P0 proof: LICHII_COOP_POSE_CAPTURE=<file> writes our Link's whole local pose (every bone: the
// rotation as RowsToQuat gives it to the packing, translation, scale) at most every 1000 / kSendHz ms, kCaptureFrames
// poses (~30 s), with the skeleton's bone names and parents first (BoneTableOf), for tests/lichii/pose_test.cpp's
// "rot32 on a captured pose stream" (POSE_CAPTURE=<file>). Off (no read, no file) without the variable. Log lines:
// "pose: capture <file>: started (<model>, <n> bones)" and "pose: capture <file>: <n> poses written, closed".
inline constexpr int kCaptureFrames = 450;
struct PoseCapture {
    std::FILE* file = nullptr;
    std::string path;
    std::uint32_t skeleton = 0;
    int frames = 0;
    std::uint64_t last_ms = 0;
    bool done = false;
};
PoseCapture& Capture() {
    static PoseCapture capture = [] {
        PoseCapture c;
        const char* v = std::getenv("LICHII_COOP_POSE_CAPTURE");
        if (v == nullptr || *v == '\0' || std::strcmp(v, "0") == 0) c.done = true;
        else c.path = v;
        return c;
    }();
    return capture;
}

// Calc thread, under the lock, after ReadLocal (s.still_outbox: every bone of this frame).
void CaptureFrame(State& s, CoopPuppet::Guest& guest, std::uint64_t player, std::uint64_t now_ms) {
    PoseCapture& c = Capture();
    if (c.done || !s.still_outbox) return;
    const Pose& pose = *s.still_outbox;
    if (c.file != nullptr && now_ms - std::min(now_ms, c.last_ms) < 1000 / kSendHz) return;
    if (c.file == nullptr || c.skeleton != pose.skeleton) {
        const auto table = BoneTableOf(guest, player);
        if (!table || table->skeleton != pose.skeleton) return;  // (again next frame)
        if (c.file == nullptr) {
            c.file = std::fopen(c.path.c_str(), "w");
            if (c.file == nullptr) {
                c.done = true;
                Say(s, "capture " + c.path + ": cannot open, no capture");
                return;
            }
            std::fprintf(c.file, "# squadala pose capture 1 (design-pose-rot32 P0)\n");
        }
        c.skeleton = pose.skeleton;
        std::fprintf(c.file, "skeleton %u %s %zu\n", static_cast<unsigned>(pose.skeleton), s.local_model.c_str(),
                     table->names.size());
        for (std::size_t i = 0; i < table->names.size(); ++i) {
            std::fprintf(c.file, "bone %zu %d %s\n", i, table->parents[i], table->names[i].c_str());
        }
        Say(s, "capture " + c.path + ": started (" + s.local_model + ", " + std::to_string(table->names.size()) +
                   " bones)");
    }
    c.last_ms = now_ms;
    std::fprintf(c.file, "frame %llu\n", static_cast<unsigned long long>(now_ms));
    for (const BonePose& b : pose.bones) {
        if (!b.rotation || !b.translation || !b.scale) continue;
        const Quat& q = *b.rotation;
        const Vec3& t = *b.translation;
        const Vec3& k = *b.scale;
        std::fprintf(c.file, "%u %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n", static_cast<unsigned>(b.bone),
                     q[0], q[1], q[2], q[3], t[0], t[1], t[2], k[0], k[1], k[2]);
    }
    if (++c.frames >= kCaptureFrames) {
        std::fclose(c.file);
        c.file = nullptr;
        c.done = true;
        Say(s, "capture " + c.path + ": " + std::to_string(c.frames) + " poses written, closed");
    }
}

inline constexpr std::uint64_t kNaviSearchMs = 500;  // as CoopFairy::Wings::kSearchMs
static_assert(kNaviMinGapMs * 2 < kFreshMs, "her slot comes well inside kFreshMs");

std::atomic<std::uint64_t>& OurNaviCell() {
    static std::atomic<std::uint64_t> navi{0};
    return navi;
}

bool NaviPoseOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_NAVI_POSE");
        return v == nullptr || std::strcmp(v, "0") != 0;
    }();
    return on;
}

std::string Hex(std::uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

std::string IdText(std::uint32_t skeleton) {
    return Hex(skeleton) + " (" + std::to_string(BoneCountOf(skeleton)) + " bones)";
}

const char* SourceName(std::size_t kind) {
    static constexpr const char* kNames[kSourceKinds] = {"horse", "shot", "form"};
    return kind < kSourceKinds ? kNames[kind] : "?";
}

// Calc thread, under the lock, sender (N5): each source's model + skeleton id, once per source (and again when its id
// changes), so the other game's copy line can be held against it.
void LogSource(State& s, std::size_t kind, std::uint64_t actor, const Skeleton& skel) {
    const std::uint32_t id = skel.id;
    const auto it = s.sources_logged.find(actor);
    if (it != s.sources_logged.end() && it->second == id) return;
    s.sources_logged[actor] = id;
    Say(s, std::string("source ") + SourceName(kind) + ": actor " + Hex(actor) + " model " + skel.model + " id " +
               IdText(id) + ", sent as its own pose");
}

// Calc thread, under the lock: every bone of a held piece, as a pose. A
// piece is small, so all its bones go, not only the ones that moved since a
// first read: the puppet's copy of the piece may start in another state
// (pulled back) than ours did.
std::optional<Pose> ReadPiece(CoopPuppet::Guest& guest, const Skeleton& skel,
                              std::uint32_t max_bones = kMaxPieceBones) {
    if (skel.count > max_bones) return std::nullopt;
    std::vector<LocalMtx> bones(skel.count);
    if (!guest.Read(skel.local, bones.data(), bones.size() * sizeof(LocalMtx))) {
        return std::nullopt;
    }
    Pose pose;
    pose.skeleton = skel.id;
    for (std::size_t i = 0; i < bones.size(); ++i) {
        const LocalMtx& b = bones[i];
        if (!std::isfinite(b.rows[0]) || !std::isfinite(b.translation[0])) return std::nullopt;
        BonePose out;
        out.bone = static_cast<std::uint16_t>(i);
        out.flags = static_cast<std::uint8_t>((b.flags & addr::kFlagMask) >> addr::kFlagShift);
        out.rotation = RowsToQuat(RowsOf(b));
        out.translation = Vec3{b.translation[0], b.translation[1], b.translation[2]};
        out.scale = Vec3{b.scale[0], b.scale[1], b.scale[2]};
        pose.bones.push_back(out);
    }
    return pose;
}

// The pieces in an actor's hands (kPieceSlots) that are out and drawn now.
std::vector<std::uint64_t> HeldPieces(CoopPuppet::Guest& guest, std::uint64_t actor) {
    namespace pa = CoopPuppet::addr;
    std::vector<std::uint64_t> out;
    std::uint64_t parts = 0, eu = 0;
    if (!ReadValue(guest, actor + pa::kActorParts, parts) || parts == 0 ||
        !ReadValue(guest, parts + pa::kPartsEquipmentUser, eu) || eu == 0) {
        return out;
    }
    for (const std::uint32_t slot : kPieceSlots) {
        const std::uint64_t link = eu + pa::kEquipSlots + pa::kEquipSlotStride * slot;
        std::uint32_t id = 0xFFFFFFFFu, state = 0;
        std::uint64_t holder = 0, piece = 0;
        if (ReadValue(guest, link + pa::kEquipSlotId, id) && id != 0xFFFFFFFFu &&
            ReadValue(guest, link + pa::kEquipSlotHolder, holder) && holder != 0 &&
            ReadValue(guest, holder + pa::kHolderActor, piece) && piece != 0 && piece != actor &&
            ReadValue(guest, piece + pa::kActorState, state) && state == pa::kStatePresent) {
            out.push_back(piece);
        }
    }
    return out;
}

// Calc thread, under the lock: the pose onto a puppet's skeleton.
// `as_id` (row 316, a fairy): the id the actor's skeleton counts as, in place of its own model's.
// anim-sync P4: with the world wrap (AtWorldBuild) and no as_id (Navi's stays direct) the pose is only prepared here,
// written by ApplyAtWorldBuild at the skeleton's world build after its AS (PublishPoses); the old kept/overwritten
// probe is blind to the AS (probe-anim-p4) and is not run then (PublishPoses counts built instead).
bool WritePose(State& s, CoopPuppet::Guest& guest, std::uint64_t actor, const Pose& pose,
               std::optional<std::uint32_t> as_id = std::nullopt, std::uint8_t number = 0, bool copy = false,
               float weight = 1.0f) {
    const auto skel = FindSkeleton(guest, actor);
    if (!skel || (as_id ? *as_id : skel->id) != pose.skeleton) return false;
    if (!as_id && g_world_wrap.load(std::memory_order_relaxed)) {
        SnapTarget t{skel->object, skel->local, actor, skel->count, number, copy, skel->model, {}, weight};
        t.bones.reserve(pose.bones.size());
        for (const BonePose& b : pose.bones) {
            if (b.bone >= skel->count) continue;
            PosedBone p;
            p.index = b.bone;
            p.flag_bits = (std::uint32_t{b.flags} << addr::kFlagShift) & addr::kFlagMask;
            if (b.rotation) {
                const Rows r = QuatToRows(*b.rotation);
                std::copy_n(r.data(), 9, p.rows);
                p.rotation = true;
            }
            if (b.translation) {
                std::copy_n(b.translation->data(), 3, p.t);
                p.translation = true;
            }
            if (b.scale) {
                std::copy_n(b.scale->data(), 3, p.s);
                p.scale = true;
            }
            t.bones.push_back(p);
        }
        // (one write per skeleton a frame, the last as the direct write's last would have been)
        const auto same = std::find_if(s.staged.begin(), s.staged.end(),
                                       [&](const SnapTarget& o) { return o.object == t.object; });
        if (same != s.staged.end()) {
            *same = std::move(t);
        } else {
            s.staged.push_back(std::move(t));
        }
        return true;
    }
    std::vector<LocalMtx> bones(skel->count);
    if (!guest.Read(skel->local, bones.data(), bones.size() * sizeof(LocalMtx))) return false;

    // Did the game keep what we wrote last frame?
    auto last = std::find_if(s.written_last.begin(), s.written_last.end(),
                             [actor](const Written& w) { return w.actor == actor; });
    if (last != s.written_last.end() && last->local == skel->local &&
        last->bone < bones.size()) {
        if (Moved(bones[last->bone].rows, last->rows, 12)) {
            ++s.overwritten;
            if (actor == s.watch_actor) ++s.watch.overwritten;
        } else {
            ++s.kept;
            if (actor == s.watch_actor) ++s.watch.kept;
        }
    }

    std::optional<std::uint16_t> probe;
    for (const BonePose& b : pose.bones) {
        if (b.bone >= bones.size()) continue;
        LocalMtx& m = bones[b.bone];
        m.flags = (m.flags & ~addr::kFlagMask) | (std::uint32_t{b.flags} << addr::kFlagShift);
        if (b.rotation) {
            const Rows r = QuatToRows(*b.rotation);
            for (std::size_t row = 0; row < 3; ++row) {
                for (std::size_t col = 0; col < 3; ++col) {
                    m.rows[row * 4 + col] = r[row * 3 + col];
                }
            }
            if (!probe) probe = b.bone;
        }
        if (b.translation) std::copy_n(b.translation->data(), 3, m.translation);
        if (b.scale) std::copy_n(b.scale->data(), 3, m.scale);
    }
    if (!guest.Write(skel->local, bones.data(), bones.size() * sizeof(LocalMtx))) return false;
    if (probe) {
        if (last == s.written_last.end()) {
            s.written_last.push_back({});
            last = s.written_last.end() - 1;
        }
        last->actor = actor;
        last->local = skel->local;
        last->bone = *probe;
        std::copy_n(bones[*probe].rows, 12, last->rows);
    }
    return true;
}

// The actor's facing in degrees: its forward axis (rotation column 2) on the
// ground plane, atan2(x, z). "-" when it cannot be read.
std::string YawText(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::array<float, 9> m{};
    if (actor == 0 || !guest.Read(actor + 0x328, m.data(), sizeof(m))) return "-";
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%.0f", std::atan2(m[2], m[8]) * 57.29578f);
    return buf;
}

}  // namespace

void SetLog(std::function<void(const std::string&)> log, bool debug, bool as_too) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.log = std::move(log);
    s.debug = debug;
    s.no_as = !as_too;
}

namespace {
std::atomic<std::uint32_t> g_as_shown{0};
}  // namespace

void SetAsShown(std::uint32_t players) { g_as_shown.store(players, std::memory_order_relaxed); }

void ResetForTests() {
    State& s = S();
    std::lock_guard lock(s.mutex);
    static_cast<StateData&>(s) = StateData();
    g_as_shown.store(0, std::memory_order_relaxed);
    g_snapshots.Reset();
    g_world_wrap.store(false);
}

bool AsShown(std::uint8_t number) {
    return number != 0 && number < 32 && (g_as_shown.load(std::memory_order_relaxed) & (1u << number)) != 0;
}

bool Drives(std::uint8_t number, std::uint64_t now_ms) {
    if (AsShown(number)) return false;  // lift-anim-0131: a carried player plays its carried pose
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (!s.no_as || number == 0 || number >= s.tracks.size()) return false;
    std::uint64_t last = 0;
    for (const auto& [skeleton, track] : s.tracks[number]) last = std::max(last, track.last_ms());
    return last != 0 && now_ms - std::min(now_ms, last) < kFreshMs;
}

bool Comes(std::uint8_t number, std::uint64_t now_ms) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (number == 0 || number >= s.tracks.size()) return false;
    std::uint64_t last = 0;
    for (const auto& [skeleton, track] : s.tracks[number]) last = std::max(last, track.last_ms());
    // (one that arrived a moment after the asker read its clock still counts; one from another time does not)
    return last != 0 && last <= now_ms + 50 && now_ms - std::min(now_ms, last) < kFreshMs;
}

ActorWrites TakeWritesOf(std::uint64_t actor) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (actor != s.watch_actor) {
        s.watch_actor = actor;
        s.watch = ActorWrites{};
        return ActorWrites{};
    }
    return std::exchange(s.watch, ActorWrites{});
}

bool Writes(std::uint8_t number, std::uint64_t now_ms) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (number == 0 || number >= s.body_written_ms.size()) return false;
    const std::uint64_t at = s.body_written_ms[number];
    return at != 0 && now_ms - std::min(now_ms, at) < kFreshMs;
}

namespace {

// Calc thread, under the lock: the pose for `actor` (a puppet or a piece in
// its hands) from `number`'s poses of that skeleton, written. Nothing when
// no pose of its skeleton has come.
enum class Wrote { none, written, refused };
Wrote WriteFor(State& s, CoopPuppet::Guest& guest, std::uint8_t number, std::uint64_t actor,
               std::uint64_t now_ms, bool body) {
    const auto skel = FindSkeleton(guest, actor);
    if (!skel) return Wrote::none;
    const std::uint32_t id = skel->id;
    std::optional<Pose> pose;
    if (number == 0) {
        if (!s.debug) return Wrote::none;
        if (s.outbox && s.outbox->skeleton == id) {
            pose = s.outbox;  // the debug puppet mirrors us
        } else {
            for (const Pose& p : s.pieces_outbox) {
                if (p.skeleton == id) pose = p;
            }
        }
    } else {
        const auto& tracks = s.tracks[number];
        const auto it = tracks.find(id);
        // puppet-anim (#36/#41): a track whose poses stopped is not written on: its last
        // pose held for ever was the puppet stuck in one animation. Its AS commands drive it.
        if (it != tracks.end() && now_ms - std::min(now_ms, it->second.last_ms()) < kFreshMs) {
            pose = it->second.At(now_ms, CoopShowDelay::Us(number) / 1000);
        }
        int moving = 0;
        const std::optional<float> u = pose && body ? s.evenness[number].Step(*pose, now_ms, &moving) : std::nullopt;
        if (u) {
            // jitter-3's proof line: how even the limbs move (0 even), and by which clock.
            // idle-twitch: and how many slow (idle) bones are being eased over their send gap.
            // puppet-smooth: by frame time, the old per-frame number, the held-then-jumped bones,
            // and the stream we send (the other side's is in its own log).
            const EvenReport& r = s.evenness[number].Last();
            char buf[288];
            std::snprintf(buf, sizeof(buf),
                          "P%u limbs: uneven %.2f (%d moving frames, %s, %zu bones eased); raw %.2f, "
                          "jumps %.1f/s; we send %d/s x %zu bones, %zu of %zu bytes",
                          static_cast<unsigned>(number), *u, moving,
                          it->second.Timed() ? "at the place's time" : "by arrival", it->second.Eased(),
                          r.raw, r.jumps_per_s, s.plan.hz, s.last_bones, s.last_bytes, s.plan.bytes);
            Say(s, buf);
        }
    }
    if (!pose) return Wrote::none;
    return WritePose(s, guest, actor, *pose, std::nullopt, number) ? Wrote::written : Wrote::refused;
}

}  // namespace

void OnCalcFrame(CoopPuppet::Guest& guest, std::uint64_t main_base,
                 const std::vector<std::pair<std::uint8_t, std::uint64_t>>& puppets,
                 std::uint64_t now_ms) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    const std::uint64_t player = main_base != 0 ? FindPlayer(guest, main_base) : 0;
    if (player != 0) {
        if (auto local = ReadLocal(s, guest, player)) {
            s.last_size = local->bones.size();
            s.outbox = std::move(local);
            s.outbox_ms = now_ms;
            CaptureFrame(s, guest, player, now_ms);  // design-pose-rot32 P0: LICHII_COOP_POSE_CAPTURE only
            s.pieces_outbox.clear();
            for (const std::uint64_t piece : HeldPieces(guest, player)) {
                if (const auto skel = FindSkeleton(guest, piece)) {
                    if (auto pose = ReadPiece(guest, *skel)) {
                        s.pieces_outbox.push_back(std::move(*pose));
                    }
                }
            }
            // Row 316: our own Navi, found here for her pose and her effects (OurNavi, the effect sender).
            if (s.navi != 0 && !CoopFairy::ActorNamed(guest, s.navi, kNaviActor)) {
                s.navi = 0;  // a load made a new one (or none)
            }
            if (s.navi == 0 && (!s.navi_searched || now_ms - std::min(now_ms, s.navi_search_ms) >= kNaviSearchMs)) {
                s.navi_searched = true;
                s.navi_search_ms = now_ms;
                s.navi = CoopFairy::FindActor(guest, main_base, kNaviActor);
            }
            const bool navi_out = s.navi != 0 && CoopFairy::ActorPresent(guest, s.navi);
            OurNaviCell().store(navi_out ? s.navi : 0, std::memory_order_relaxed);
            // Her pose (NaviSkeletonId), while she is out: not a held piece (navi-pose-budget, TakeOutgoing).
            s.navi_outbox.reset();
            if (NaviPoseOn()) {
                if (navi_out) {
                    if (const auto skel = FindSkeleton(guest, s.navi)) {
                        if (auto pose = ReadPiece(guest, *skel)) {
                            pose->skeleton = NaviSkeletonId(skel->count);
                            s.navi_outbox = std::move(*pose);
                        }
                    }
                }
            }
            // anim-sync-all P1: our copies' bodies (our Epona), every bone; one source per skeleton id (B2).
            s.copies_outbox.clear();
            s.form_copy.reset();
            s.shot_copy.reset();
            if (CopyPoseOn()) {
                for (std::size_t k = 0; k < s.sources.size(); ++k) {
                    for (const std::uint64_t actor : s.sources[k]) {
                        if (actor == 0 || actor == player) continue;
                        const auto skel = FindSkeleton(guest, actor);
                        if (!skel || skel->model.empty()) continue;
                        LogSource(s, k, actor, *skel);
                        auto pose = ReadPiece(guest, *skel, static_cast<std::uint32_t>(kMaxBones));
                        if (!pose || std::any_of(s.copies_outbox.begin(), s.copies_outbox.end(),
                                                 [&](const Pose& p) { return p.skeleton == pose->skeleton; })) {
                            continue;
                        }
                        if (k == static_cast<std::size_t>(SourceKind::form) && !s.form_copy) {
                            s.form_copy = s.copies_outbox.size();
                            s.form_model = skel->model;
                        }
                        if (k == static_cast<std::size_t>(SourceKind::shot) && !s.shot_copy) {
                            s.shot_copy = s.copies_outbox.size();  // the newest first (Sync::PoseSources)
                        }
                        s.copies_outbox.push_back(std::move(*pose));
                    }
                }
            }
            ++s.outbox_serial;
        }
    }
    if (player == 0) {
        OurNaviCell().store(0, std::memory_order_relaxed);  // no Link (title, a load): no Navi of ours to send
    }
    for (const auto& [number, actor] : puppets) {
        if (actor == 0 || number >= s.tracks.size()) continue;
        if (AsShown(number)) continue;  // lift-anim-0131: carried: its AS command shows it, not its bones
        const Wrote body = WriteFor(s, guest, number, actor, now_ms, true);
        if (actor == s.watch_actor) {
            ++(body == Wrote::written ? s.watch.written : body == Wrote::refused ? s.watch.refused : s.watch.none);
        }
        if (body == Wrote::written) {
            ++s.written;
            s.body_written_ms[number] = now_ms;
        } else if (body == Wrote::refused ||
                   (number != 0 && !s.tracks[number].empty())) {
            ++s.refused;  // poses come, none of this puppet's skeleton (age)
        }
        for (const std::uint64_t piece : HeldPieces(guest, actor)) {
            const Wrote w = WriteFor(s, guest, number, piece, now_ms, false);
            if (w == Wrote::written) {
                ++s.pieces_written;
            }
        }
    }
    if (s.written_last.size() > kWrittenKeep) {
        s.written_last.erase(s.written_last.begin(),
                             s.written_last.end() - static_cast<std::ptrdiff_t>(kWrittenKeep));
    }
    if (s.debug && now_ms - s.log_ms >= 1000) {
        s.log_ms = now_ms;
        // Facing, for checking that a puppet turns with its player: ours and
        // each puppet's, from the actor's rotation (+0x328).
        std::string facing = "; yaw ours " + YawText(guest, player);
        for (const auto& [number, actor] : puppets) {
            facing += ", P" + std::to_string(number) + " " + YawText(guest, actor);
        }
        Say(s, (s.local_model.empty() ? std::string("?") : s.local_model) + " " +
                   std::to_string(s.first.size()) + " bones, " + std::to_string(s.last_size) +
                   " moving; " + std::to_string(s.sent) + " sent/s, " +
                   std::to_string(s.received) + " received/s (" + std::to_string(s.late) + " late), " +
                   std::to_string(s.written) +
                   " written/s, " + std::to_string(s.refused) + " refused/s; held pieces " +
                   std::to_string(s.pieces_outbox.size()) + " ours, " +
                   std::to_string(s.pieces_sent_n) + " sent/s, " + std::to_string(s.pieces_written) +
                   " written/s; Navi " + std::to_string(s.navi_sent_n) + " sent/s; " +
                   // anim-sync P4: at the world build, built from ours or not (the old probe is blind to the AS)
                   (AtWorldBuild() ? "at the world build: built " : "last write kept ") + std::to_string(s.kept) +
                   (AtWorldBuild() ? ", not built " : ", overwritten ") + std::to_string(s.overwritten) +
                   // anim-sync-all P1 (N1, B4): our copies' poses sent (bones in the newest), theirs written on our
                   // copies, whether the copy's game kept them, and copies still waiting for a whole track (B3).
                   "; copies " + std::to_string(s.copies_outbox.size()) + " ours, " +
                   std::to_string(s.copies_sent_n) + " sent/s x " + std::to_string(s.copies_bones) + " bones, " +
                   std::to_string(s.copies_written) + " written/s, kept " + std::to_string(s.copies_kept) +
                   ", overwritten " + std::to_string(s.copies_overwritten) + ", waiting " +
                   std::to_string(s.copies_waiting) + ", no track " + std::to_string(s.copies_unmatched) + facing);
        s.sent = s.received = s.written = s.refused = s.kept = s.overwritten = s.late = 0;
        s.pieces_sent_n = s.pieces_written = s.navi_sent_n = 0;
        s.copies_sent_n = s.copies_written = s.copies_kept = s.copies_overwritten = s.copies_waiting = 0;
        s.copies_unmatched = 0;
    }
}

bool CopyPoseOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_COPY_POSE");
        return v == nullptr || std::strcmp(v, "0") != 0;
    }();
    return on;
}

void SetSources(SourceKind kind, std::vector<std::uint64_t> actors) {
    const auto k = static_cast<std::size_t>(kind);
    if (k >= kSourceKinds) return;
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.sources[k] = std::move(actors);
    // A source again later (a new ride) is logged again.
    std::erase_if(s.sources_logged, [&](const auto& kv) {
        return std::none_of(s.sources.begin(), s.sources.end(), [&](const auto& kind) {
            return std::find(kind.begin(), kind.end(), kv.first) != kind.end();
        });
    });
}

namespace {

std::uint64_t CopyKey(std::uint8_t number, std::uint32_t skeleton) {
    return (std::uint64_t{number} << 32) | skeleton;
}

// Under the lock: player `number`'s track of `skeleton` when a pose of it came in the last kFreshMs.
const Track* FreshTrack(const State& s, std::uint8_t number, std::uint32_t skeleton, std::uint64_t now_ms) {
    if (number == 0 || number >= s.tracks.size()) return nullptr;
    const auto& tracks = s.tracks[number];
    const auto it = tracks.find(skeleton);
    if (it == tracks.end() || now_ms - std::min(now_ms, it->second.last_ms()) >= kFreshMs) return nullptr;
    return &it->second;
}

// B3: every bone of the skeleton has come once (Fill keeps each), or kCopyWholeMs since a copy first waited on it.
bool CopyWhole(const State& s, std::uint8_t number, std::uint32_t skeleton, const Track& track, std::uint64_t now_ms) {
    if (track.Bones() >= BoneCountOf(skeleton)) return true;
    const auto since = s.copy_since_ms.find(CopyKey(number, skeleton));
    return since != s.copy_since_ms.end() && now_ms - std::min(now_ms, since->second) >= kCopyWholeMs;
}

// Under the lock, receiver (N5): copy `t` (chosen for its player and id) logged when first chosen and whenever its
// player's fresh track of that id comes or goes. Without one: that player's fresh tracks of more than kMaxPieceBones
// bones (bodies: Link's and any source's), so a source whose id differs from the copy's shows here.
void LogCopy(State& s, CoopPuppet::Guest& guest, const CopyTarget& t, std::uint32_t skeleton, bool matched,
             std::uint64_t now_ms) {
    const auto it = s.copies_logged.find(t.actor);
    if (it != s.copies_logged.end() && it->second.number == t.number && it->second.skeleton == skeleton &&
        it->second.matched == matched) {
        return;
    }
    s.copies_logged[t.actor] = StateData::CopyLogged{t.number, skeleton, matched};
    const auto skel = FindSkeleton(guest, t.actor);
    std::string line = "copy of P" + std::to_string(t.number) + ": actor " + Hex(t.actor) + " model " +
                       (skel ? skel->model : std::string("?")) + " id " + IdText(skeleton);
    if (matched) {
        line += ": matched, P" + std::to_string(t.number) + "'s track of it is fresh";
    } else {
        line += ": unmatched, no fresh track of it from P" + std::to_string(t.number) + "; its fresh bodies:";
        bool any = false;
        if (t.number < s.tracks.size()) {
            for (const auto& [id, track] : s.tracks[t.number]) {
                if (BoneCountOf(id) <= kMaxPieceBones || now_ms - std::min(now_ms, track.last_ms()) >= kFreshMs) continue;
                line += " " + IdText(id);
                any = true;
            }
        }
        if (!any) line += " none";
    }
    Say(s, line);
}

bool DrivesCopyLocked(const State& s, std::uint8_t number, std::uint32_t skeleton, std::uint64_t now_ms) {
    if (!s.no_as || !CopyPoseOn()) return false;  // LICHII_COOP_POSE_AS=1: the AS commands play as well
    const Track* track = FreshTrack(s, number, skeleton, now_ms);
    return track != nullptr && CopyWhole(s, number, skeleton, *track, now_ms);
}

}  // namespace

void WriteCopies(CoopPuppet::Guest& guest, const std::vector<CopyTarget>& targets, std::uint64_t now_ms) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    // B2: one copy per player and skeleton id, the newest (highest order); the others keep their AS.
    struct Chosen {
        const CopyTarget* target = nullptr;
        std::uint32_t skeleton = 0;
        std::string model;
    };
    std::map<std::uint64_t, Chosen> chosen;
    if (CopyPoseOn()) {
        for (const CopyTarget& t : targets) {
            if (t.actor == 0 || t.number == 0 || t.number >= s.tracks.size()) continue;
            const auto skel = FindSkeleton(guest, t.actor);
            if (!skel) continue;
            const std::uint32_t id = skel->id;
            Chosen& c = chosen[CopyKey(t.number, id)];
            if (c.target == nullptr || t.order > c.target->order) c = Chosen{&t, id, skel->model};
        }
    }
    std::map<std::uint64_t, StateData::CopyDrive> drive;
    for (const auto& [key, c] : chosen) {
        const CopyTarget& t = *c.target;
        drive[t.actor] = StateData::CopyDrive{t.number, c.skeleton};
        const Track* track = FreshTrack(s, t.number, c.skeleton, now_ms);
        LogCopy(s, guest, t, c.skeleton, track != nullptr, now_ms);
        if (track == nullptr) {
            ++s.copies_unmatched;
            s.copy_since_ms.erase(key);  // none (an older game) or stopped: its AS commands, as before
            continue;
        }
        s.copy_since_ms.emplace(key, now_ms);
        if (!CopyWhole(s, t.number, c.skeleton, *track, now_ms)) {
            ++s.copies_waiting;  // B3: not a mixed body (part pose, part AS frame)
            continue;
        }
        const auto pose = track->At(now_ms, CoopShowDelay::Us(t.number) / 1000);
        if (!pose) continue;
        const unsigned kept = s.kept, overwritten = s.overwritten;
        if (WritePose(s, guest, t.actor, *pose, std::nullopt, t.number, true)) {
            ++s.copies_written;
            s.copies_kept += s.kept - kept;
            s.copies_overwritten += s.overwritten - overwritten;
            // fix-form-puppet-mirror-0144 (proof, receiver): the puppets' Evenness on the copy's shown pose (its
            // form, its Epona): held-then-jumping limbs show as jumps; one line per copy per kFormProofMs.
            int moving = 0;
            if (const auto u = s.copy_even[t.actor].Step(*pose, now_ms, &moving)) {
                std::uint64_t& said = s.copy_even_said_ms[t.actor];
                if (said == 0 || now_ms - std::min(now_ms, said) >= kFormProofMs) {
                    said = now_ms;
                    const EvenReport& r = s.copy_even[t.actor].Last();
                    char buf[288];
                    std::snprintf(buf, sizeof(buf),
                                  "copy of P%u %.120s limbs: uneven %.2f, jumps %.1f/s (raw %.2f, %d moving frames)",
                                  static_cast<unsigned>(t.number), c.model.c_str(), *u, r.jumps_per_s, r.raw, moving);
                    Say(s, buf);
                }
            }
        }
    }
    std::erase_if(s.copy_even, [&](const auto& kv) { return drive.count(kv.first) == 0; });
    std::erase_if(s.copy_even_said_ms, [&](const auto& kv) { return drive.count(kv.first) == 0; });
    std::erase_if(s.copy_since_ms, [&](const auto& kv) { return chosen.count(kv.first) == 0; });
    std::erase_if(s.copies_logged, [&](const auto& kv) { return drive.count(kv.first) == 0; });
    s.copy_targets = std::move(drive);
    if (s.written_last.size() > kWrittenKeep) {
        s.written_last.erase(s.written_last.begin(),
                             s.written_last.end() - static_cast<std::ptrdiff_t>(kWrittenKeep));
    }
}

bool DrivesCopy(std::uint8_t number, std::uint32_t skeleton, std::uint64_t now_ms) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    return DrivesCopyLocked(s, number, skeleton, now_ms);
}

bool DrivesCopyActor(std::uint64_t actor, std::uint64_t now_ms) {
    if (actor == 0) return false;
    State& s = S();
    std::lock_guard lock(s.mutex);
    const auto it = s.copy_targets.find(actor);
    return it != s.copy_targets.end() && DrivesCopyLocked(s, it->second.number, it->second.skeleton, now_ms);
}

void SetWorldWrap(bool in) { g_world_wrap.store(in); }

bool AtWorldBuild() { return g_world_wrap.load(std::memory_order_relaxed); }

bool CharacterPoseOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_CHARACTER_POSE");
        return v == nullptr || std::strcmp(v, "0") != 0;
    }();
    return on && AtWorldBuild();
}

void NoteBodies(CoopPuppet::Guest& guest, const std::vector<std::pair<std::uint8_t, std::uint64_t>>& bodies,
                std::uint64_t now_ms) {
    if (!CharacterPoseOn()) return;
    State& s = S();
    std::lock_guard lock(s.mutex);
    for (const auto& [number, actor] : bodies) {
        if (number == 0 || number >= s.tracks.size() || actor == 0) continue;
        std::uint32_t theirs = 0;  // their newest fresh body pose (bigger than a held piece)
        std::uint64_t last = 0;
        const auto skel = FindSkeleton(guest, actor);
        if (!skel) continue;
        bool fits = false;
        for (const auto& [id, track] : s.tracks[number]) {
            if (BoneCountOf(id) <= kMaxPieceBones || now_ms - std::min(now_ms, track.last_ms()) >= kFreshMs) continue;
            fits = fits || id == skel->id;
            if (track.last_ms() >= last) {
                last = track.last_ms();
                theirs = id;
            }
        }
        if (fits) s.fits_ms[number] = now_ms;
        if (theirs == 0) continue;  // no pose comes: nothing to say
        const std::uint8_t say = fits ? 1 : 2;
        if (s.fits_said[number] == say) continue;
        s.fits_said[number] = say;
        Say(s, "P" + std::to_string(number) + "'s character body (" + std::to_string(skel->count) + " bones, id " +
                   Hex(skel->id) + ") " +
                   (fits ? "takes its player's poses"
                         : "does not take its player's poses (theirs: id " + Hex(theirs) +
                               "): its animation commands show it"));
    }
}

bool Fits(std::uint8_t number, std::uint64_t now_ms) {
    if (!CharacterPoseOn()) return false;
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (number == 0 || number >= s.fits_ms.size()) return false;
    const std::uint64_t at = s.fits_ms[number];
    return at != 0 && at <= now_ms + 50 && now_ms - std::min(now_ms, at) < kFreshMs;
}

bool FormPoseOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_FORM_POSE");
        return v == nullptr || std::strcmp(v, "0") != 0;
    }();
    return on;
}

namespace {

// Calc thread, under the lock: a snapshot taken back from the game threads, counted per actor (published, built).
void Tally(State& s, const Snapshot& old) {
    for (std::size_t i = 0; i < old.targets.size(); ++i) {
        const SnapTarget& t = old.targets[i];
        const bool built = old.built[i].load(std::memory_order_relaxed) != 0;
        auto& c = s.built_counts[t.actor];
        ++c.published;
        c.built += built ? 1 : 0;
        c.number = t.number;
        c.copy = t.copy;
        c.model = t.model;
        // (the old kept/overwritten counts now mean: drawn from ours or not, the blind probe being off)
        ++(built ? s.kept : s.overwritten);
        if (t.copy) ++(built ? s.copies_kept : s.copies_overwritten);
        if (t.actor == s.watch_actor) ++(built ? s.watch.kept : s.watch.overwritten);
    }
}

}  // namespace

void PublishPoses() {
    if (!g_world_wrap.load(std::memory_order_relaxed)) return;
    State& s = S();
    std::lock_guard lock(s.mutex);
    // Nothing staged: nothing published (null), so every skeleton build takes the fast path again (audit v4-17 #2).
    std::unique_ptr<Snapshot> snap;
    if (!s.staged.empty()) {
        snap = std::make_unique<Snapshot>();
        snap->made_ms = SteadyMs();
        snap->targets = std::move(s.staged);
        snap->built = std::make_unique<std::atomic<std::uint8_t>[]>(snap->targets.size());
        for (std::size_t i = 0; i < snap->targets.size(); ++i) snap->built[i].store(0, std::memory_order_relaxed);
    }
    s.staged.clear();
    // (SnapshotRcu, coop_pose.h: a replaced snapshot is freed once every wrap that may hold it has left)
    // (Tally runs on the replaced snapshot inside Publish, before its Reclaim can free it: audit v4-17 round 2)
    g_snapshots.Publish(std::move(snap), [&s](const Snapshot& old) { Tally(s, old); });
    if (g_snapshots.Held() > 64 && !s.retired_said) {
        s.retired_said = true;
        Say(s, "the world build's wraps held a snapshot over 64 frames (" + std::to_string(g_snapshots.Held()) +
                   " not freed yet)");
    }
    const std::uint64_t now = SteadyMs();
    if (now - std::min(now, s.built_ms) < 1000) return;
    s.built_ms = now;
    // design-anim-sync-p4-r3 step 4 (case b): a copy published a whole second and never built from its skeleton (the
    // skeleton we write is not the one drawn): said once per actor, debug or not.
    // Issue #242: said-once marks of copies long gone (their addresses only grew over a session) past a cap.
    CoopMemProbe::TrimToLive(s.not_built_said, CoopMemProbe::kNoteCap,
                             [&s](std::uint64_t a) { return s.built_counts.count(a) != 0; });
    for (const auto& [actor, c] : s.built_counts) {
        if (c.published == 0 || c.built != 0 || !s.not_built_said.insert(actor).second) continue;
        if (s.log) {
            s.log("pose: P" + std::to_string(c.number) + "'s " + (c.model.empty() ? std::string("?") : c.model) +
                  (c.copy ? " copy" : " puppet") + " was not built from its skeleton this second (published " +
                  std::to_string(c.published) + ", built 0): culled, or the skeleton written is not the one drawn");
        }
    }
    s.built_counts.clear();
}

bool ApplyAtWorldBuild(CoopPuppet::Guest& guest, std::uint64_t skeleton) {
    if (skeleton == 0 || g_snapshots.Empty()) return false;  // (the fast path)
    const auto pin = g_snapshots.Enter();
    const Snapshot* snap = pin.snap;
    bool wrote = false;
    if (snap != nullptr) {
        for (std::size_t i = 0; i < snap->targets.size(); ++i) {
            const SnapTarget& t = snap->targets[i];
            if (t.object != skeleton) continue;
            // review-design-anim-sync-p4-r3 item 2: a snapshot is up to a frame old; a freed actor's skeleton address
            // reused by another model must get nothing of ours: its local array and bone count must still be ours.
            std::uint64_t local = 0;
            std::uint16_t count = 0;
            const std::uint64_t now = SteadyMs();
            if (now - std::min(now, snap->made_ms) > kSnapshotMaxMs ||
                !guest.Read(skeleton + addr::kLocalArray, &local, sizeof local) || local != t.local ||
                !guest.Read(skeleton + addr::kBoneCount, &count, sizeof count) || count != t.count) {
                break;
            }
            for (const PosedBone& b : t.bones) {
                if (b.index >= t.count) continue;
                const std::uint64_t at = t.local + std::uint64_t{b.index} * addr::kLocalStride;
                LocalMtx m;
                if (!guest.Read(at, &m, sizeof m)) continue;
                if (t.weight < 1.0f) {
                    // Fading in or out (design-boss-copies-0152 P5): between its own animation and the pose. A flag says
                    // a part may be skipped: only where both say so.
                    const float w = std::max(0.0f, t.weight);
                    m.flags = (m.flags & ~addr::kFlagMask) | (m.flags & b.flag_bits);
                    if (b.rotation) {
                        const Rows r = QuatToRows(Nlerp(RowsToQuat(RowsOf(m)), RowsToQuat(b.Turn()), w));
                        for (std::size_t row = 0; row < 3; ++row) {
                            for (std::size_t col = 0; col < 3; ++col) m.rows[row * 4 + col] = r[row * 3 + col];
                        }
                    }
                    for (std::size_t k = 0; k < 3; ++k) {
                        if (b.translation) m.translation[k] += (b.t[k] - m.translation[k]) * w;
                        if (b.scale) m.scale[k] += (b.s[k] - m.scale[k]) * w;
                    }
                    wrote = guest.Write(at, &m, sizeof m) || wrote;
                    continue;
                }
                m.flags = (m.flags & ~addr::kFlagMask) | b.flag_bits;
                if (b.rotation) {
                    for (std::size_t row = 0; row < 3; ++row) {
                        for (std::size_t col = 0; col < 3; ++col) m.rows[row * 4 + col] = b.rows[row * 3 + col];
                    }
                }
                if (b.translation) std::copy_n(b.t, 3, m.translation);
                if (b.scale) std::copy_n(b.s, 3, m.scale);
                wrote = guest.Write(at, &m, sizeof m) || wrote;
            }
            snap->built[i].store(1, std::memory_order_relaxed);
            break;
        }
    }
    g_snapshots.Leave(pin);
    return wrote;
}

std::optional<Pose> ReadBody(CoopPuppet::Guest& guest, std::uint64_t actor) {
    const auto skel = FindSkeleton(guest, actor);
    if (!skel) return std::nullopt;
    auto pose = ReadPiece(guest, *skel, static_cast<std::uint32_t>(kMaxSkeletonBones));
    if (!pose) return std::nullopt;
    if (pose->bones.size() > kMaxBones) pose->bones.resize(kMaxBones);
    const auto packs = [](const Vec3& v) {  // (PackUnit's +-4)
        return std::fabs(v[0]) < 4.0f && std::fabs(v[1]) < 4.0f && std::fabs(v[2]) < 4.0f;
    };
    for (BonePose& b : pose->bones) {
        if (b.translation && !packs(*b.translation)) b.translation.reset();
        if (b.scale && !packs(*b.scale)) b.scale.reset();
    }
    return pose;
}

bool StageBody(CoopPuppet::Guest& guest, std::uint64_t actor, const Pose& pose, std::uint8_t number, float weight) {
    if (actor == 0 || !AtWorldBuild()) return false;
    State& s = S();
    std::lock_guard lock(s.mutex);
    return WritePose(s, guest, actor, pose, std::nullopt, number, true, weight);
}

std::size_t RetiredForTests() {
    State& s = S();
    std::lock_guard lock(s.mutex);
    return g_snapshots.Held();
}

namespace {

std::vector<proto::PoseBone> Encode(const Pose& pose) {
    std::vector<proto::PoseBone> bones;
    bones.reserve(pose.bones.size());
    for (const BonePose& b : pose.bones) {
        proto::PoseBone out;
        out.bone = b.bone;
        out.flags = b.flags;
        if (b.rotation) out.rotation = PackRot32(*b.rotation);
        if (b.translation) out.translation = PackUnit(*b.translation);
        if (b.scale) out.scale = PackUnit(*b.scale);
        bones.push_back(out);
    }
    return bones;
}

// fix-form-puppet-mirror-0144 (proof, sender): our form's body in this send. Kept over kFormProofMs: the send that left
// most of its changed bones out; then one line (deciding fields first).
void NoteFormSend(State& s, const Pose& form, const BonePicker& picker, std::size_t cap, std::uint64_t now_ms) {
    auto& f = s.form_proof;
    if (f.model != s.form_model || f.since_ms == 0 || f.since_ms > now_ms || now_ms - f.last_ms > kFreshMs) {
        f = {};
        f.model = s.form_model;
        f.since_ms = now_ms;
    }
    const std::size_t out = picker.LastLeftOut(), changed = picker.LastChanged();
    if (!f.any || out > f.left_out || (out == f.left_out && changed > f.changed)) {
        f.any = true;
        f.left_out = out;
        f.changed = changed;
        f.cap = cap;
    }
    f.bones = form.bones.size();
    f.last_ms = now_ms;
    if (now_ms - f.since_ms < kFormProofMs) return;
    char buf[288];
    std::snprintf(buf, sizeof(buf), "form body %.120s: %zu bones, changed %zu, left out %zu a send (max), cap %zu B",
                  f.model.c_str(), f.bones, f.changed, f.left_out, f.cap);
    Say(s, buf);
    f.since_ms = now_ms;
    f.any = false;
    f.left_out = f.changed = f.cap = 0;
}

}  // namespace

std::uint64_t OurNavi() {
    return OurNaviCell().load(std::memory_order_relaxed);
}

bool WriteNavi(CoopPuppet::Guest& guest, std::uint8_t number, std::uint64_t fairy, std::uint64_t now_ms) {
    if (!NaviPoseOn() || fairy == 0 || number == 0) return false;
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (number >= s.tracks.size()) return false;
    const auto skel = FindSkeleton(guest, fairy);
    if (!skel) return false;
    const std::uint32_t id = NaviSkeletonId(skel->count);
    const auto& tracks = s.tracks[number];
    const auto it = tracks.find(id);
    // A stopped stream (their Navi put away, a load) is not held for ever: the caller's fallback beat takes over.
    if (it == tracks.end() || now_ms - std::min(now_ms, it->second.last_ms()) >= kFreshMs) return false;
    const auto pose = it->second.At(now_ms, CoopShowDelay::Us(number) / 1000);
    if (!pose || !WritePose(s, guest, fairy, *pose, id)) return false;
    ++s.navi_written;
    return true;
}

std::vector<proto::PlayerPose> TakeOutgoing(std::uint64_t server_now_us, std::uint64_t now_ms) {
    std::vector<proto::PlayerPose> out;
    State& s = S();
    std::lock_guard lock(s.mutex);
    // puppet-smooth: who watches our stream = the other players whose body poses reach us (the
    // server forwards poses both ways by the same interest), each counted once.
    std::size_t watchers = 0;
    for (std::size_t n = 1; n < s.tracks.size(); ++n) {
        for (const auto& [skeleton, track] : s.tracks[n]) {
            if (BoneCountOf(skeleton) > kMaxPieceBones &&
                now_ms - std::min(now_ms, track.last_ms()) < kFreshMs) {
                ++watchers;
                break;
            }
        }
    }
    s.plan = PlanFor(watchers);
    if (!s.outbox || s.outbox_serial == s.sent_serial ||
        now_ms - s.last_send_ms < s.plan.IntervalMs()) {
        return out;
    }
    s.sent_serial = s.outbox_serial;
    // puppet-smooth: on the rate's own beat, not "an interval after the network thread's tick
    // that passed it" (that rounded every interval up to the next tick: fewer sends a second
    // than the rate, unevenly spaced). A late send (a stall) starts the beat again from now.
    const std::uint64_t interval = s.plan.IntervalMs();
    s.last_send_ms = now_ms - s.last_send_ms < 2 * interval ? s.last_send_ms + interval : now_ms;
    proto::PlayerPose body;
    // jitter-3: stamped with the frame it was read on, not with this send.
    const std::uint64_t age_us = s.outbox_ms != 0 && s.outbox_ms <= now_ms && now_ms - s.outbox_ms < 1000
                                     ? (now_ms - s.outbox_ms) * 1000
                                     : 0;
    body.time = {server_now_us - std::min(server_now_us, age_us), ++s.sequence};
    body.skeleton = s.outbox->skeleton;
    // Sent even with no bone changed: the receiver keeps its puppet's pose
    // fresh (Drives) and its blend interval right.
    // puppet-budget: everything this send carries fits plan.bytes on the wire (headers included):
    // first up to kStillBones whole bones (issue 152: a bone held still at its own value), then
    // our live form's body (fix-form-puppet-mirror-0144) in at most kFormBodyQuarters / 4 of what is left, then
    // the held pieces (issue 158) and our other copies' bodies in at most half of what is left, then Link's moving
    // bones in the rest, then our Navi (row 316) in what those leave. A bone that goes whole is not sent again as
    // a moving one. No form source: the picks are as before it (half for the pieces).
    std::size_t left = s.plan.bytes - kPoseHeaderBytes;
    std::vector<proto::PoseBone> whole;
    if (s.still_outbox && s.still_outbox->skeleton == body.skeleton) {
        whole = s.still_picker.Pick(body.skeleton, Encode(*s.still_outbox), now_ms, kStillBones, left);
    }
    std::vector<std::uint16_t> going;
    going.reserve(whole.size());
    for (const proto::PoseBone& b : whole) {
        going.push_back(b.bone);
        left -= WireBytes(b);
    }
    // Each piece in our hands as a pose of its own skeleton: its changed bones, and the rest
    // now and then while it holds still (a late joiner, a lost packet). The first piece to
    // pick turns each send, so one piece moving all the time never starves another.
    // anim-sync-all P1 (B4): our copies' bodies (our Epona) share the pieces' half and their turn, each by its own
    // picker (B1: changed bones first, the refresh tier for the rest); never bytes Link's moving bones keep.
    // fix-form-puppet-mirror-0144: our form's body is not one of them: it picks first, in its own larger share
    // (kFormBodyQuarters), stamped as Link's pose (read on his frame); the others share half of what it leaves.
    std::vector<proto::PlayerPose> pieces;
    // fix-hookshot-chain-puppet-0144: with no form, our newest live hookshot chain leads the same way, in
    // kShotBodyQuarters / 4: its 128 bones all move while it flies, and as one of the extras (half of what is left, in
    // turn with the held pieces) it never came whole on the others' copy at 4+ watchers before the tip was back
    // (B3 waits for every bone), so they saw the tip only.
    const Pose* form = s.form_copy && *s.form_copy < s.copies_outbox.size() ? &s.copies_outbox[*s.form_copy] : nullptr;
    const Pose* shot = form == nullptr && s.shot_copy && *s.shot_copy < s.copies_outbox.size()
                           ? &s.copies_outbox[*s.shot_copy]
                           : nullptr;
    const Pose* lead = form != nullptr ? form : shot;
    if (lead != nullptr) {
        auto& p = s.copies_sent[lead->skeleton];
        p.out_ms = now_ms;
        p.picker.SetLean(true);
        const std::size_t cap = left * (form != nullptr ? kFormBodyQuarters : kShotBodyQuarters) / 4;
        if (cap > kPoseHeaderBytes) {
            proto::PlayerPose m;
            m.time = {body.time.server_time_us, 0};
            m.skeleton = lead->skeleton;
            m.bones = p.picker.Pick(lead->skeleton, Encode(*lead), now_ms, cap - kPoseHeaderBytes);
            if (form != nullptr) NoteFormSend(s, *form, p.picker, cap, now_ms);
            if (!m.bones.empty()) {
                ++s.copies_sent_n;
                s.copies_bones = m.bones.size();
                left -= WireBytes(m);
                pieces.push_back(std::move(m));
            }
        }
    }
    std::size_t room = left / 2;
    struct Extra {
        const Pose* pose = nullptr;
        BonePicker* picker = nullptr;
        bool copy = false;
    };
    std::vector<Extra> extras;
    for (const Pose& piece : s.pieces_outbox) {
        auto& p = s.pieces_sent[piece.skeleton];
        p.out_ms = now_ms;
        extras.push_back(Extra{&piece, &p.picker, false});
    }
    for (const Pose& body_copy : s.copies_outbox) {
        if (&body_copy == lead) continue;  // (picked above)
        auto& p = s.copies_sent[body_copy.skeleton];
        p.out_ms = now_ms;
        extras.push_back(Extra{&body_copy, &p.picker, true});
    }
    const std::size_t n_extras = extras.size();
    const std::size_t turn = n_extras == 0 ? 0 : s.piece_turn++ % n_extras;
    for (std::size_t k = 0; k < n_extras; ++k) {
        const Extra& e = extras[(turn + k) % n_extras];
        if (room <= kPoseHeaderBytes) continue;
        proto::PlayerPose m;
        // A copy's body was read on Link's frame: stamped as his pose is (shown in step with him).
        m.time = {e.copy ? body.time.server_time_us : server_now_us, 0};
        m.skeleton = e.pose->skeleton;
        m.bones = e.picker->Pick(e.pose->skeleton, Encode(*e.pose), now_ms, room - kPoseHeaderBytes);
        if (m.bones.empty()) continue;
        if (e.copy) {
            ++s.copies_sent_n;
            s.copies_bones = m.bones.size();
        }
        room -= WireBytes(m);
        left -= WireBytes(m);
        pieces.push_back(std::move(m));
    }
    // navi-pose-budget (next-audit F1): our Navi apart from the held pieces. Her wings and hover change
    // every frame, so as a held piece she took her whole share of every send (~420 B of the 864 B floor)
    // and Link's moving bones per send fell by half at 3+ players. Now she goes in what his moving bones
    // leave, plus, when that left her out for kNaviMinGapMs (Link walking on a small share fills it all),
    // one slot of at most 1 / kNaviSlotDiv of what is left before his moving bones: her most-changed bones,
    // the rest a send later. Her stream so never stops for kFreshMs while she is out (no flip to the other
    // games' local beat and back), and his body gives her about a quarter of one send in ~4.
    const auto& navi = s.navi_outbox;
    State::PieceSent* navi_p = nullptr;
    proto::PlayerPose navi_m;
    const auto pick_navi = [&](std::size_t bytes) {
        if (navi_p == nullptr || !navi_m.bones.empty() || bytes <= kPoseHeaderBytes) return;
        navi_m.time = {server_now_us, 0};
        navi_m.skeleton = navi->skeleton;
        navi_m.bones = navi_p->picker.Pick(navi->skeleton, Encode(*navi), now_ms, bytes - kPoseHeaderBytes);
        if (!navi_m.bones.empty()) left -= WireBytes(navi_m);
    };
    if (navi) {
        navi_p = &s.pieces_sent[navi->skeleton];
        navi_p->out_ms = now_ms;
        if (now_ms - std::min(now_ms, s.navi_sent_ms) >= kNaviMinGapMs) pick_navi(left / kNaviSlotDiv);
    }
    const std::vector<proto::PoseBone> moving = s.picker.Pick(body.skeleton, Encode(*s.outbox), now_ms, left, going);
    for (const proto::PoseBone& b : moving) left -= WireBytes(b);
    body.bones = MergeBones(moving, whole);
    pick_navi(left);  // not yet in this send: what his moving bones left
    if (!navi_m.bones.empty()) {
        s.navi_sent_ms = now_ms;
        pieces.push_back(std::move(navi_m));
        ++s.navi_sent_n;
    }
    s.last_bones = body.bones.size();
    s.last_bytes = WireBytes(body);
    out.push_back(std::move(body));
    ++s.sent;
    for (proto::PlayerPose& m : pieces) {
        m.time.sequence = ++s.sequence;
        s.last_bytes += WireBytes(m);
        const bool navi = s.navi_outbox && m.skeleton == s.navi_outbox->skeleton;
        const bool copy = std::any_of(s.copies_outbox.begin(), s.copies_outbox.end(),
                                      [&](const Pose& p) { return p.skeleton == m.skeleton; });
        out.push_back(std::move(m));
        if (!navi && !copy) ++s.pieces_sent_n;
    }
    std::erase_if(s.pieces_sent, [&](const auto& kv) {
        return now_ms - kv.second.out_ms > 10 * kPieceRefreshMs;  // put away long ago
    });
    std::erase_if(s.copies_sent, [&](const auto& kv) {
        return now_ms - kv.second.out_ms > 10 * kPieceRefreshMs;  // a source gone long ago
    });
    return out;
}

void Send(coop::net::Client& client, std::uint64_t now_ms) {
    const std::uint64_t server_now_us = client.server_now_us();
    SetClock(server_now_us, now_ms);
    for (const proto::PlayerPose& m : TakeOutgoing(server_now_us, now_ms)) {
        client.send(m);
    }
}

void OnEvent(const coop::net::Event& event, std::uint64_t now_ms) {
    if (event.kind != coop::net::EventKind::message) return;
    const auto* m = std::get_if<proto::PlayerPose>(&event.message);
    if (m == nullptr) return;
    Receive(*m, now_ms);
}

void SetClock(std::uint64_t server_now_us, std::uint64_t now_ms) {
    if (server_now_us == 0) return;
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.offset_ms = static_cast<std::int64_t>(server_now_us / 1000) - static_cast<std::int64_t>(now_ms);
}

void Receive(const proto::PlayerPose& m, std::uint64_t now_ms) {
    Pose pose;
    pose.skeleton = m.skeleton;
    pose.bones.reserve(m.bones.size());
    for (const proto::PoseBone& b : m.bones) {
        BonePose out;
        out.bone = b.bone;
        out.flags = b.flags;
        if (b.rotation) out.rotation = UnpackRot32(*b.rotation);
        if (b.translation) out.translation = UnpackUnit(*b.translation);
        if (b.scale) out.scale = UnpackUnit(*b.scale);
        pose.bones.push_back(out);
    }
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (m.player_number == 0 || m.player_number >= s.tracks.size()) return;
    // design-sync-smoothness-0152 P2: PLAYER_POSE comes order-free. One older than the newest taken for its skeleton
    // came late: drawn as the newest it would pull the limbs back for a frame; the newer one already said more.
    // (The parts of one send share its stamp: equal is not late.)
    {
        proto::SampleTime& newest = s.newest_pose[m.player_number][m.skeleton];
        if (proto::late_stamp(m.time, newest)) {
            ++s.late;
            return;
        }
        if (m.time.server_time_us != 0) newest = m.time;
    }
    auto& tracks = s.tracks[m.player_number];
    auto& track = tracks[m.skeleton];
    // jitter-3: its sample time on our clock (sane: not ahead, not stale).
    std::uint64_t made_ms = 0;
    if (s.offset_ms && m.time.server_time_us != 0) {
        const std::int64_t made = static_cast<std::int64_t>(m.time.server_time_us / 1000) - *s.offset_ms;
        if (made > 0 && static_cast<std::uint64_t>(made) <= now_ms + 50 &&
            now_ms - std::min(now_ms, static_cast<std::uint64_t>(made)) < 2000) {
            made_ms = static_cast<std::uint64_t>(made);
        }
    }
    auto& heard = s.heard[m.player_number][m.skeleton];
    for (const proto::PoseBone& b : m.bones) {
        if (b.bone >= kMaxBones) continue;
        if (heard.size() <= b.bone) heard.resize(std::size_t{b.bone} + 1, 0);
        heard[b.bone] = now_ms;
    }
    track.Add(std::move(pose), now_ms, made_ms);  // idle-twitch: slow bones eased
    // Skeletons not heard from for a while (a piece put away, the other age).
    std::erase_if(tracks, [&](const auto& kv) {
        return now_ms - std::min(now_ms, kv.second.last_ms()) > kTrackForgetMs;
    });
    while (tracks.size() > kMaxTracks) {
        auto oldest = tracks.begin();
        for (auto it = tracks.begin(); it != tracks.end(); ++it) {
            if (it->second.last_ms() < oldest->second.last_ms()) oldest = it;
        }
        tracks.erase(oldest);
    }
    std::erase_if(s.heard[m.player_number], [&](const auto& kv) { return !tracks.contains(kv.first); });
    std::erase_if(s.newest_pose[m.player_number], [&](const auto& kv) { return !tracks.contains(kv.first); });
    ++s.received;
}

std::optional<Quat> LocalRotation(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint16_t bone) {
    const auto skel = actor != 0 ? FindSkeleton(guest, actor) : std::nullopt;
    LocalMtx m{};
    if (!skel || bone >= skel->count ||
        !guest.Read(skel->local + std::uint64_t{bone} * addr::kLocalStride, &m, sizeof m)) {
        return std::nullopt;
    }
    return RowsToQuat(RowsOf(m));
}

std::optional<Quat> HeardRotation(std::uint8_t number, std::uint32_t skeleton, std::uint16_t bone) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (number >= s.tracks.size()) return std::nullopt;
    const auto it = s.tracks[number].find(skeleton);
    if (it == s.tracks[number].end()) return std::nullopt;
    Pose none;
    none.skeleton = skeleton;
    for (const BonePose& b : it->second.Fill(std::move(none)).bones) {
        if (b.bone == bone) return b.rotation;
    }
    return std::nullopt;
}

std::vector<std::uint16_t> BonesHeard(std::uint8_t number, std::uint32_t skeleton, std::uint64_t since_ms) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    std::vector<std::uint16_t> out;
    if (number >= s.heard.size()) return out;
    const auto it = s.heard[number].find(skeleton);
    if (it == s.heard[number].end()) return out;
    for (std::size_t b = 0; b < it->second.size(); ++b) {
        if (it->second[b] != 0 && it->second[b] >= since_ms) out.push_back(static_cast<std::uint16_t>(b));
    }
    return out;
}

}  // namespace CoopPose
