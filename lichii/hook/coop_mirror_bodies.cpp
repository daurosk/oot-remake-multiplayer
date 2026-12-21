// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_mirror_bodies.h"

#include <algorithm>
#include <cstring>

namespace CoopMirrorBodies {

bool InMirrorRoom(std::string_view scene, const proto::Vec3& at) {
    if (scene.empty()) {
        return false;
    }
    if (scene != kTempleScene) {
        return true;  // (the boss rush's Dark Link stage: the scene is his room)
    }
    const float z_lo = std::min(kRoomDoorZA, kRoomDoorZB), z_hi = std::max(kRoomDoorZA, kRoomDoorZB);
    return std::fabs(at[0] - kRoomDoorX) <= kRoomHalfWidthM && at[2] > z_lo && at[2] < z_hi &&
           std::fabs(at[1] - kRoomDoorY) <= kRoomHalfHeightM;
}

Rows RowsOfYaw(float yaw) {
    const float sn = std::sin(yaw), cs = std::cos(yaw);
    return Rows{cs, 0.0f, sn, 0.0f, 1.0f, 0.0f, -sn, 0.0f, cs};
}

float YawOf(const std::array<float, 9>& rows) { return std::atan2(rows[2], rows[8]); }

Sender::Out Sender::Tick(const std::optional<Ours>& ours, std::string_view scene, bool can_send, std::uint64_t now_ms) {
    Out out;
    const bool live = can_send && ours && ours->alive && !scene.empty() && scene.size() <= proto::kMaxSceneChars &&
                      !ours->animation.empty() && ours->animation.size() <= proto::kMaxMirrorAnimationChars &&
                      std::isfinite(ours->place[0]) && std::isfinite(ours->place[1]) && std::isfinite(ours->place[2]) &&
                      std::fabs(ours->place[0]) <= proto::kMaxMirrorPlace &&
                      std::fabs(ours->place[1]) <= proto::kMaxMirrorPlace &&
                      std::fabs(ours->place[2]) <= proto::kMaxMirrorPlace;
    if (!live || (on_ && scene != scene_)) {  // (a scene change ends this epoch; the next frame starts a new one)
        if (on_) {
            on_ = false;
            proto::MirrorBody off;
            off.epoch = epoch_;
            off.scene = scene_;
            out.body = off;
            out.reliable = true;
            out.line = std::string("our Dark Link's body ended (") +
                       (!can_send ? "no session or switched off"
                        : !ours   ? "gone from our walk"
                        : !ours->alive ? "dead"
                        : scene != scene_ ? "scene change"
                                          : "nothing read") +
                       "): off said (epoch " + std::to_string(epoch_) + ")";
        }
        return out;
    }
    const bool fresh = !on_ || ours->actor != actor_ || scene != scene_;
    if (!fresh && now_ms - last_ms_ < kSendEveryMs) {
        return out;
    }
    if (fresh) {
        ++epoch_;
        if (epoch_ == 0) {
            epoch_ = 1;
        }
        on_ = true;
        actor_ = ours->actor;
        scene_ = std::string(scene);
        out.line = "our Dark Link's body said to the others (epoch " + std::to_string(epoch_) + ", " + scene_ + ")";
    }
    last_ms_ = now_ms;
    proto::MirrorBody on;
    on.epoch = epoch_;
    on.flags = proto::kMirrorOn;
    on.scene = scene_;
    on.place = ours->place;
    on.yaw = std::isfinite(ours->yaw) ? std::remainder(ours->yaw, 6.2831853f) : 0.0f;
    on.yaw = std::clamp(on.yaw, -proto::kMaxMirrorYaw, proto::kMaxMirrorYaw);
    on.animation = ours->animation;
    on.frame = std::isfinite(ours->frame) ? std::clamp(ours->frame, 0.0f, proto::kMaxMirrorFrame) : 0.0f;
    out.body = std::move(on);
    return out;
}

std::optional<std::string> Bodies::Heard(const proto::MirrorBody& m, std::uint64_t now_ms) {
    const std::uint8_t player = m.player_number;
    if (player == 0 || player > proto::kMaxPlayers || m.epoch == 0) {
        return std::nullopt;
    }
    const std::string who = "P" + std::to_string(player) + "'s Dark Link";
    if (const auto ended = ended_.find(player); ended != ended_.end() && m.epoch <= ended->second) {
        return std::nullopt;  // (a sample of an ended epoch, late on the other channel)
    }
    const auto it = by_player_.find(player);
    if (it != by_player_.end() && m.epoch < it->second.last.epoch) {
        return std::nullopt;  // (an older mirror's)
    }
    if ((m.flags & proto::kMirrorOn) == 0) {
        ended_[player] = m.epoch;
        if (it != by_player_.end()) {
            by_player_.erase(it);
            return who + ": ended (epoch " + std::to_string(m.epoch) + ")";
        }
        return std::nullopt;
    }
    const bool starts = it == by_player_.end() || it->second.last.epoch != m.epoch;
    by_player_[player] = Entry{m, now_ms};
    if (starts) {
        return who + ": heard (epoch " + std::to_string(m.epoch) + ", " + m.scene + ")";
    }
    return std::nullopt;
}

void Bodies::Left(std::uint8_t player) {
    by_player_.erase(player);
    ended_.erase(player);
}

void Bodies::Clear() {
    by_player_.clear();
    ended_.clear();
}

std::vector<Show> Bodies::Plan(std::string_view scene, const std::optional<proto::Vec3>& our_link,
                               std::uint64_t now_ms) const {
    std::vector<std::pair<float, Show>> near;
    if (!our_link || !InMirrorRoom(scene, *our_link)) {
        return {};
    }
    for (const auto& [player, e] : by_player_) {
        const proto::MirrorBody& m = e.last;
        if ((m.flags & proto::kMirrorOn) == 0 || m.scene != scene || now_ms < e.heard_ms ||
            now_ms - e.heard_ms > kStaleMs || !InMirrorRoom(scene, m.place)) {
            continue;
        }
        float d2 = 0.0f;
        for (std::size_t i = 0; i < 3; ++i) {
            const float d = m.place[i] - (*our_link)[i];
            d2 += d * d;
        }
        near.emplace_back(d2, Show{player, m.epoch, m.place, m.yaw, m.animation, m.frame, e.heard_ms});
    }
    std::stable_sort(near.begin(), near.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<Show> out;
    for (auto& [d2, s] : near) {
        if (out.size() >= kMaxShown) {
            break;
        }
        out.push_back(std::move(s));
    }
    return out;
}

float FrameNow(float frame, std::uint64_t heard_ms, std::uint64_t now_ms) {
    const std::uint64_t lead = now_ms > heard_ms ? std::min(now_ms - heard_ms, kLeadCapMs) : 0;
    return frame + static_cast<float>(lead) * kFramesPerMs;
}

PlayStep Decide(std::string_view slot_name, std::optional<float> slot_frame, std::string_view want, float want_frame) {
    if (want.empty()) {
        return PlayStep::none;
    }
    if (slot_name != want) {
        return PlayStep::play;
    }
    // design-boss-copy-smooth-0151 P1 (row 413's rule): the playing frame is the slot's timer since its play, so it
    // is a place in the animation only near its start; past that the body's own playback runs (never seeked to a
    // timer past its animation's end: one frozen pose).
    if (slot_frame && std::isfinite(want_frame) && want_frame <= CoopNpcAnim::kStartWindow &&
        std::fabs(*slot_frame - want_frame) > kFrameSlack) {
        return PlayStep::frame;
    }
    return PlayStep::none;
}

std::uint64_t AsController(const ReadFn& read, std::uint64_t actor) {
    std::uint64_t table = 0, as = 0, inner = 0, controller = 0;
    std::int32_t count = 0;
    if (actor == 0 || !read(actor + addr::kActorComponents, &table, 8) || table == 0 ||
        !read(table + addr::kComponentsAs, &as, 8) || as == 0 || !read(as + addr::kAsInner, &inner, 8) || inner == 0 ||
        !read(inner + addr::kAsController, &controller, 8) || controller == 0 ||
        !read(controller + addr::kAsSlotCount, &count, 4) || count < 1 || count > 64) {
        return 0;
    }
    return controller;
}

namespace {
std::uint64_t Slot0(const ReadFn& read, std::uint64_t controller) {
    std::uint64_t array = 0, slot = 0;
    if (controller == 0 || !read(controller + addr::kAsSlotArray, &array, 8) || array == 0 || !read(array, &slot, 8)) {
        return 0;
    }
    return slot;
}
}  // namespace

std::string SlotName(const ReadFn& read, std::uint64_t controller) {
    const std::uint64_t slot = Slot0(read, controller);
    std::uint64_t at = 0;
    std::array<char, addr::kNameCell> text{};
    if (slot == 0 || !read(slot + addr::kAsSlotName, &at, 8) || at == 0 || !read(at, text.data(), text.size())) {
        return {};
    }
    return std::string(text.data(), strnlen(text.data(), text.size()));
}

std::optional<float> SlotFrame(const ReadFn& read, std::uint64_t controller) {
    const std::uint64_t slot = Slot0(read, controller);
    float frame = 0.0f;
    if (slot == 0 || !read(slot + addr::kAsSlotPlayFrame, &frame, 4) || !std::isfinite(frame)) {
        return std::nullopt;
    }
    return frame;
}

std::array<std::uint8_t, addr::kPlayRequestSize> PlayRequest(std::uint64_t actor, std::uint64_t name_at) {
    std::array<std::uint8_t, addr::kPlayRequestSize> request{};
    const std::int32_t slot = 0;
    const float rate = 1.0f, unset = -1.0f;
    std::memcpy(request.data() + 0x00, &actor, 8);
    std::memcpy(request.data() + 0x08, &name_at, 8);
    std::memcpy(request.data() + 0x10, &slot, 4);
    std::memcpy(request.data() + 0x14, &rate, 4);
    std::memcpy(request.data() + 0x18, &unset, 4);
    std::memcpy(request.data() + 0x1c, &unset, 4);
    return request;
}

}  // namespace CoopMirrorBodies
