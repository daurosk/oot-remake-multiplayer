// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_boss_bones.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <mutex>
#include <utility>

#include "coop_copy_delay.h"
#include "coop_every.h"
#include "coop_puppet.h"

namespace CoopBossBones {
namespace {

using CoopPose::BonePose;

// The message without its bones: header, player, id, epoch, time, sequence, skeleton, total, count.
constexpr std::size_t kHeaderBytes = 4 + 1 + 10 + 2 + 8 + 4 + 4 + 2 + 2;

proto::PoseBone Packed(const BonePose& b) {
    proto::PoseBone out;
    out.bone = b.bone;
    out.flags = b.flags;
    if (b.rotation) out.rotation = CoopPose::PackRot32(*b.rotation);
    if (b.translation) out.translation = CoopPose::PackUnit(*b.translation);
    if (b.scale) out.scale = CoopPose::PackUnit(*b.scale);
    return out;
}

using Units = std::optional<std::array<std::int16_t, 3>>;
bool Changed(const Units& then, const Units& now) {
    if (then.has_value() != now.has_value()) return true;
    if (!now) return false;
    for (std::size_t i = 0; i < 3; ++i) {
        if (std::abs(int{(*then)[i]} - int{(*now)[i]}) > kUnitStep) return true;
    }
    return false;
}

CoopPose::Vec3 Lerp(const CoopPose::Vec3& a, const CoopPose::Vec3& b, float f) {
    return {a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f, a[2] + (b[2] - a[2]) * f};
}

}  // namespace

// ---------------------------------------------------------------- the owner's stream

std::size_t Encoder::WireBytes(const proto::ObjectPose& pose) {
    std::size_t n = kHeaderBytes;
    for (const proto::PoseBone& b : pose.bones) n += CoopPose::WireBytes(b);
    return n;
}

proto::ObjectPose Encoder::Next(std::uint32_t skeleton, const Body& body, std::uint64_t now_us) {
    if (skeleton != skeleton_ || body.size() != bones_.size()) {
        *this = Encoder{};
        skeleton_ = skeleton;
        bones_.resize(body.size());
    }
    proto::ObjectPose out;
    out.skeleton = skeleton;
    out.total = static_cast<std::uint16_t>(body.size());
    const std::size_t total = body.size();
    if (total == 0) return out;
    // How many bones go whole in this send: a quarter each at the start, then all of them once every kWholeUs.
    std::size_t whole = 0;
    if (started_ < total) {
        whole = (total + kFirstSends - 1) / kFirstSends;
    } else {
        const std::uint64_t since = std::min(kWholeUs, now_us - std::min(now_us, last_us_));
        whole = static_cast<std::size_t>((total * since + kWholeUs - 1) / kWholeUs);
    }
    whole = std::clamp<std::size_t>(whole, 1, total);
    last_us_ = now_us;
    std::vector<std::uint8_t> goes_whole(total, 0);
    for (std::size_t k = 0; k < whole; ++k) goes_whole[(cursor_ + k) % total] = 1;
    cursor_ = (cursor_ + whole) % total;
    started_ = std::min(total, started_ + whole);
    for (std::size_t i = 0; i < total; ++i) {
        Bone& had = bones_[i];
        proto::PoseBone now = Packed(body[i]);
        now.bone = static_cast<std::uint16_t>(i);
        if (goes_whole[i]) {
            // (a value new with this one goes a second time too; not at the start, where all of them are)
            const auto told = [&had](bool changed, int before) {
                return !had.whole ? kTold : changed ? 1 : std::min(kTold, before + 1);
            };
            had.rotation_told =
                told(now.rotation != had.sent.rotation || now.flags != had.sent.flags, had.rotation_told);
            had.translation_told = told(Changed(had.sent.translation, now.translation), had.translation_told);
            had.scale_told = told(Changed(had.sent.scale, now.scale), had.scale_told);
            had.sent = now;
            had.whole = true;
            out.bones.push_back(now);
            continue;
        }
        if (!had.whole) continue;  // (its first word is a whole one)
        if (now.rotation != had.sent.rotation || now.flags != had.sent.flags) {
            had.sent.rotation = now.rotation;
            had.sent.flags = now.flags;
            had.rotation_told = 0;
        }
        if (Changed(had.sent.translation, now.translation)) {
            had.sent.translation = now.translation;
            had.translation_told = 0;
        }
        if (Changed(had.sent.scale, now.scale)) {
            had.sent.scale = now.scale;
            had.scale_told = 0;
        }
        proto::PoseBone lean;
        lean.bone = now.bone;
        lean.flags = had.sent.flags;
        bool any = false;
        const auto tell = [&any](int& told) {
            if (told >= kTold) return false;
            ++told;
            any = true;
            return true;
        };
        if (tell(had.rotation_told)) lean.rotation = had.sent.rotation;
        if (tell(had.translation_told)) lean.translation = had.sent.translation;
        if (tell(had.scale_told)) lean.scale = had.sent.scale;
        if (any) out.bones.push_back(lean);
    }
    return out;
}

std::vector<proto::ObjectId> Fit(std::vector<Load> loads, std::size_t bytes_per_second) {
    std::stable_sort(loads.begin(), loads.end(), [](const Load& a, const Load& b) {
        return a.part != b.part ? !a.part : a.id < b.id;
    });
    std::vector<proto::ObjectId> out;
    double used = 0.0;
    for (const Load& l : loads) {
        const double needs = static_cast<double>(l.bytes) * 1e6 / static_cast<double>(kSlowestUs);
        if (used + needs > static_cast<double>(bytes_per_second) * (l.on ? 1.1 : 1.0)) continue;
        used += needs;
        out.push_back(l.id);
    }
    return out;
}

// ---------------------------------------------------------------- the copy's side

void Track::Start(const proto::ObjectPose& pose) {
    *this = Track{};
    player_ = pose.player_number;
    epoch_ = pose.epoch;
    skeleton_ = pose.skeleton;
    body_.resize(pose.total);
    for (std::size_t i = 0; i < body_.size(); ++i) body_[i].bone = static_cast<std::uint16_t>(i);
    first_us_.assign(pose.total, 0);
    parts_came_.assign(pose.total, 0);
}

Track::Took Track::Add(const proto::ObjectPose& pose, std::uint64_t now_us) {
    if (heard_us_ != 0 && pose.epoch != epoch_ && static_cast<std::int16_t>(pose.epoch - epoch_) < 0) {
        return Took::stale;  // (an owner before this one)
    }
    if (heard_us_ == 0 || pose.epoch != epoch_ || pose.player_number != player_ || pose.skeleton != skeleton_ ||
        pose.total != body_.size()) {
        Start(pose);
    } else if (proto::late_stamp(pose.time, newest_) || pose.time.server_time_us == newest_.server_time_us) {
        return Took::late;
    }
    // After a silence, or with the owner's clock set back: no blend from the old poses.
    if (!poses_.empty() && (pose.time.server_time_us < poses_.back().time ||
                            pose.time.server_time_us - poses_.back().time > kQuietUs)) {
        poses_.clear();
    }
    newest_ = pose.time;
    heard_us_ = now_us != 0 ? now_us : 1;
    for (const proto::PoseBone& b : pose.bones) {
        if (b.bone >= body_.size()) continue;
        BonePose& to = body_[b.bone];
        to.flags = b.flags;
        if (b.rotation) to.rotation = CoopPose::UnpackRot32(*b.rotation);
        if (b.translation) to.translation = CoopPose::UnpackUnit(*b.translation);
        if (b.scale) to.scale = CoopPose::UnpackUnit(*b.scale);
        if (first_us_[b.bone] == 0) first_us_[b.bone] = heard_us_;
        if (b.translation || b.scale) parts_came_[b.bone] = 1;
    }
    if (!whole_) {
        whole_ = true;
        for (std::size_t i = 0; i < body_.size() && whole_; ++i) {
            whole_ = body_[i].rotation && first_us_[i] != 0 &&
                     (parts_came_[i] != 0 || heard_us_ - std::min(heard_us_, first_us_[i]) >= kPartsWaitUs);
        }
    }
    if (whole_) {
        poses_.push_back({pose.time.server_time_us, body_});
        if (poses_.size() > kKeepPoses) poses_.pop_front();
    }
    return Took::yes;
}

std::optional<CoopPose::Pose> Track::At(std::uint64_t t) const {
    if (poses_.empty() || t < poses_.front().time) return std::nullopt;
    CoopPose::Pose out;
    out.skeleton = skeleton_;
    if (t >= poses_.back().time) {
        if (t - poses_.back().time > kQuietUs) return std::nullopt;
        out.bones = poses_.back().body;
        return out;
    }
    std::size_t i = 1;
    while (poses_[i].time <= t) ++i;
    const Kept& a = poses_[i - 1];
    const Kept& b = poses_[i];
    const float f = static_cast<float>(t - a.time) / static_cast<float>(b.time - a.time);
    out.bones = f < 0.5f ? a.body : b.body;  // (the flags, and a part only one of them has: the nearer one's)
    for (std::size_t k = 0; k < out.bones.size(); ++k) {
        const BonePose& x = a.body[k];
        const BonePose& y = b.body[k];
        BonePose& to = out.bones[k];
        if (x.rotation && y.rotation) to.rotation = CoopPose::Nlerp(*x.rotation, *y.rotation, f);
        if (x.translation && y.translation) to.translation = Lerp(*x.translation, *y.translation, f);
        if (x.scale && y.scale) to.scale = Lerp(*x.scale, *y.scale, f);
    }
    return out;
}

float Fade::Step(bool on, std::uint64_t now_us) {
    const std::uint64_t dt = last_us_ == 0 ? 0 : now_us - std::min(now_us, last_us_);
    last_us_ = now_us != 0 ? now_us : 1;
    const float step = static_cast<float>(std::min(dt, kFadeUs)) / static_cast<float>(kFadeUs);
    weight_ = std::clamp(weight_ + (on ? step : -step), 0.0f, 1.0f);
    return weight_;
}

// ---------------------------------------------------------------- the game's side

namespace {

struct Read {
    std::uint64_t steady_us = 0;
    std::optional<proto::Vec3> place;
    CoopPose::Pose pose;
};
struct Ours {
    proto::ObjectId id;
    bool part = false;
    std::deque<Read> reads;  // the newest last, kReads of them
    Encoder encoder;
    std::size_t bytes = 0;   // of a pose, lately
    bool on = false;
    std::uint64_t sent_us = 0;
};
constexpr std::size_t kReads = 3;
struct Copy {
    Shown want;
    std::uint64_t seen_us = 0;  // when Show last named it
    Fade fade;
    std::optional<CoopPose::Pose> last;  // what it fades out from
};
struct State {
    std::mutex mutex;
    std::map<std::uint64_t, Ours> ours;  // by actor
    double budget = 0.0;                 // bytes that may go now
    std::uint64_t budget_us = 0;
    std::uint32_t sequence = 0;
    std::map<proto::ObjectId, Track> tracks;
    std::map<std::uint64_t, Copy> copies;  // by actor
    std::map<std::uint64_t, std::uint64_t> give_way;  // by actor: until
    std::uint64_t show_us = 0;
    Counts counts;
};
State& S() {
    static State state;
    return state;
}
std::atomic<bool> g_on{false};
constexpr std::uint64_t kGiveWayUs = 100'000;   // (said each game frame while it lasts)
constexpr std::uint64_t kShowStaleUs = 250'000;  // the present stopped placing copies: a load, a pause
constexpr std::uint64_t kRunOnUs = 50'000;       // a calc frame this long after the place was worked out
constexpr std::size_t kMaxTracks = 64;
constexpr std::uint64_t kTrackForgetUs = 5'000'000;

float Apart2(const proto::Vec3& a, const proto::Vec3& b) {
    float d = 0.0f;
    for (std::size_t i = 0; i < 3; ++i) d += (a[i] - b[i]) * (a[i] - b[i]);
    return std::isfinite(d) ? d : std::numeric_limits<float>::max();
}

}  // namespace

void SetOn(bool on) { g_on.store(on, std::memory_order_relaxed); }
bool On() { return g_on.load(std::memory_order_relaxed); }

void SetSources(std::vector<Source> sources) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (!On()) sources.clear();
    std::erase_if(s.ours, [&sources](const auto& kv) {
        return std::none_of(sources.begin(), sources.end(), [&kv](const Source& x) {
            return x.actor == kv.first && x.id == kv.second.id;
        });
    });
    for (const Source& x : sources) {
        Ours& o = s.ours[x.actor];
        o.id = x.id;
        o.part = x.part;
    }
}

std::vector<proto::ObjectPose> Outgoing(const std::vector<proto::ObjectSample>& samples, std::size_t watchers,
                                        std::uint64_t now_us, std::uint64_t steady_us) {
    std::vector<proto::ObjectPose> out;
    if (!On() || watchers == 0 || samples.empty()) return out;
    State& s = S();
    std::lock_guard lock(s.mutex);
    const std::size_t rate = BudgetFor(watchers);
    // Refilled with time; a quarter of a second at most, so the first sends (all bones whole) are not held up.
    const double burst = static_cast<double>(rate) / 4.0;
    s.budget = s.budget_us == 0 ? burst
                                : std::min(burst, s.budget + static_cast<double>(rate) *
                                                                 static_cast<double>(now_us - std::min(now_us, s.budget_us)) / 1e6);
    s.budget_us = now_us;
    // Which of them fit at all.
    std::vector<Load> loads;
    for (const auto& [actor, o] : s.ours) {
        if (o.reads.empty()) continue;
        const std::size_t guess = kHeaderBytes + o.reads.back().pose.bones.size() * 8;
        loads.push_back({o.id, o.part, o.bytes != 0 ? o.bytes : guess, o.on});
    }
    const std::vector<proto::ObjectId> fit = Fit(std::move(loads), rate);
    struct Due {
        Ours* ours = nullptr;
        const proto::ObjectSample* sample = nullptr;
    };
    std::vector<Due> due;
    for (auto& [actor, o] : s.ours) {
        const bool on = std::find(fit.begin(), fit.end(), o.id) != fit.end();
        if (o.on && !on) o.encoder = Encoder{};
        o.on = on;
        if (!on) continue;
        for (const proto::ObjectSample& sample : samples) {
            // A dying boss's body is its game's own (a ragdoll, its death scene): each game shows its own.
            if (sample.id == o.id && !(sample.state.life && sample.state.life->max > 0 && sample.state.life->life <= 0)) {
                due.push_back({&o, &sample});
                break;
            }
        }
    }
    // The one that waited longest first: over the budget each gets fewer, none stops.
    std::stable_sort(due.begin(), due.end(), [](const Due& a, const Due& b) { return a.ours->sent_us < b.ours->sent_us; });
    for (const Due& d : due) {
        Ours& o = *d.ours;
        // The read of the sample's own frame: the one whose place is the sample's (the newest of equals: it rests).
        const Read* read = nullptr;
        float best = std::numeric_limits<float>::max();
        for (auto it = o.reads.rbegin(); it != o.reads.rend(); ++it) {
            if (steady_us - std::min(steady_us, it->steady_us) > kCaptureUs) continue;
            const float apart = it->place && d.sample->state.position ? Apart2(*it->place, *d.sample->state.position) : 0.0f;
            if (read == nullptr || apart < best) {
                read = &*it;
                best = apart;
            }
        }
        if (read == nullptr) continue;
        if (s.budget <= 0.0) {
            ++s.counts.left_out;
            continue;
        }
        proto::ObjectPose pose = o.encoder.Next(read->pose.skeleton, read->pose.bones, now_us);
        if (pose.total == 0) continue;
        pose.id = o.id;
        pose.epoch = d.sample->epoch;
        pose.time = {d.sample->state.time.server_time_us, ++s.sequence};
        const std::size_t bytes = Encoder::WireBytes(pose);
        o.bytes = o.bytes == 0 ? bytes : (o.bytes * 7 + bytes) / 8;
        o.sent_us = now_us;
        s.budget -= static_cast<double>(bytes);
        ++s.counts.sent;
        s.counts.sent_bytes += bytes;
        out.push_back(std::move(pose));
    }
    return out;
}

void Receive(const proto::ObjectPose& pose, std::uint64_t now_us) {
    if (!On() || pose.player_number == 0 || pose.total == 0) return;
    State& s = S();
    std::lock_guard lock(s.mutex);
    ++s.counts.received;
    if (!s.tracks.contains(pose.id)) {
        std::erase_if(s.tracks, [now_us](const auto& kv) {
            return now_us - std::min(now_us, kv.second.HeardUs()) > kTrackForgetUs;
        });
        if (s.tracks.size() >= kMaxTracks) return;
    }
    Track& track = s.tracks[pose.id];
    const std::uint64_t before = track.Epoch() == pose.epoch ? track.NewestUs() : 0;
    if (track.Add(pose, now_us) != Track::Took::yes) {
        ++s.counts.late;
        return;
    }
    if (pose.time.server_time_us != 0) {  // P6: how it came
        CoopCopyDelay::Instance().Bones(pose.player_number, pose.time.server_time_us, now_us, before);
    }
}

void Show(std::vector<Shown> shown, std::uint64_t steady_us) {
    if (!On()) return;
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.show_us = steady_us;
    for (const Shown& w : shown) {
        if (w.actor == 0 || w.owner == 0) continue;
        Copy& c = s.copies[w.actor];
        if (c.want.actor != 0 && c.want.id != w.id) c = Copy{};  // (its address used again by another)
        c.want = w;
        c.seen_us = steady_us;
    }
}

void GiveWay(std::uint64_t actor, std::uint64_t steady_us) {
    if (!On()) return;
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (s.copies.contains(actor)) s.give_way[actor] = steady_us + kGiveWayUs;
}

bool Drives(std::uint64_t actor) {
    if (!On()) return false;
    State& s = S();
    std::lock_guard lock(s.mutex);
    const auto it = s.copies.find(actor);
    return it != s.copies.end() && it->second.fade.Weight() > 0.5f;
}

void OnCalcFrame(CoopPuppet::Guest& guest, std::uint64_t steady_us) {
    if (!On()) return;
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (s.ours.empty() && s.copies.empty()) return;
    const std::uint64_t began = CoopEvery::NowUs();
    for (auto& [actor, o] : s.ours) {
        auto pose = CoopPose::ReadBody(guest, actor);
        if (!pose) continue;
        Read r;
        r.steady_us = steady_us;
        proto::Vec3 at{};
        if (guest.Read(actor + CoopPuppet::addr::kActorPosition, at.data(), sizeof(at))) r.place = at;
        r.pose = std::move(*pose);
        o.reads.push_back(std::move(r));
        if (o.reads.size() > kReads) o.reads.pop_front();
    }
    std::erase_if(s.give_way, [steady_us](const auto& kv) { return kv.second <= steady_us; });
    const bool placing = steady_us - std::min(steady_us, s.show_us) <= kShowStaleUs;
    for (auto it = s.copies.begin(); it != s.copies.end();) {
        Copy& c = it->second;
        std::optional<CoopPose::Pose> pose;
        // Only while the last Show names it (else ours now, dying, in our event, gone).
        if (placing && c.seen_us == s.show_us && !s.give_way.contains(it->first)) {
            const auto track = s.tracks.find(c.want.id);
            if (track != s.tracks.end() && track->second.Player() == c.want.owner) {
                // The place runs on from when the present worked it out to this frame: the bones with it.
                pose = track->second.At(c.want.t + std::min(kRunOnUs, steady_us - std::min(steady_us, c.seen_us)));
            }
        }
        const float weight = c.fade.Step(pose.has_value(), steady_us);
        if (pose) c.last = std::move(pose);
        if (weight <= 0.0f) {
            c.last.reset();
            if (!placing || c.seen_us != s.show_us) {
                it = s.copies.erase(it);
                continue;
            }
        } else if (c.last) {
            // (a skeleton that is not the owner's, or gone, takes none: its animation shows it)
            if (CoopPose::StageBody(guest, it->first, *c.last, c.want.owner, weight)) {
                ++s.counts.written;
            } else {
                ++s.counts.refused;
                c = Copy{c.want, c.seen_us, Fade{}, std::nullopt};
            }
        }
        ++it;
    }
    const std::uint64_t took = CoopEvery::NowUs() - began;
    ++s.counts.frames;
    s.counts.cost_us += took;
    s.counts.cost_most_us = std::max(s.counts.cost_most_us, took);
}

void Reset() {
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.ours.clear();
    s.budget = 0.0;
    s.budget_us = 0;
    s.tracks.clear();
    s.copies.clear();
    s.give_way.clear();
    s.show_us = 0;
    s.counts = {};
}

Counts TakeCounts() {
    State& s = S();
    std::lock_guard lock(s.mutex);
    return std::exchange(s.counts, Counts{});
}

}  // namespace CoopBossBones
