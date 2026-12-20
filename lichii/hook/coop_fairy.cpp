// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_fairy.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <iterator>
#include <string_view>
#include <utility>

#include "coop_form_anchor.h"
#include "coop_objects_sync.h"
#include "coop_pose.h"

namespace CoopFairy {

std::string FairyActorFor(const Settings& settings, std::optional<std::size_t> copy) {
    if (settings.look_copies == 0 || (settings.copies_off && settings.copies_off())) {
        // no copies, or the game will not make them here (fix-fairy-no-pack-0142): the game's actor, as before row 316
        return settings.actor;
    }
    if (copy && *copy >= 1 && *copy <= settings.look_copies) {
        return CoopPuppet::LookItemName(settings.actor, *copy);   // her player's colours
    }
    if (settings.look_neutral > settings.look_copies) {
        // No copy of her player's yet (not painted, more players than slots): the neutral copy, never the game's
        // actor, whose textures your own Navi's colours are drawn on.
        return CoopPuppet::LookItemName(settings.actor, settings.look_neutral);
    }
    return settings.actor;
}

namespace {

constexpr float kTwoPi = 6.28318530718f;

float Distance(const Vec3& a, const Vec3& b) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

using CoopPuppet::Mat3;
constexpr Mat3 kIdentity{1, 0, 0, 0, 1, 0, 0, 0, 1};

// Rows of 3, as the actors hold their matrices.
Vec3 Apply(const Mat3& m, const Vec3& v) {
    return {m[0] * v[0] + m[1] * v[1] + m[2] * v[2], m[3] * v[0] + m[4] * v[1] + m[5] * v[2],
            m[6] * v[0] + m[7] * v[1] + m[8] * v[2]};
}

Mat3 Transpose(const Mat3& m) {
    return {m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8]};
}

Mat3 Mul(const Mat3& a, const Mat3& b) {
    Mat3 out{};
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3; ++k) {
            out[r * 3 + k] = a[r * 3] * b[k] + a[r * 3 + 1] * b[3 + k] + a[r * 3 + 2] * b[6 + k];
        }
    }
    return out;
}

template <std::size_t N>
bool Finite(const std::array<float, N>& v) {
    return std::all_of(v.begin(), v.end(), [](float f) { return std::isfinite(f); });
}

} // namespace

// ---------------------------------------------------------------- row 316: our Navi, sent

std::optional<coop::protocol::NaviSample> NaviSender::Tick(const NaviSeen& navi,
                                                           const std::optional<Vec3>& link_position,
                                                           const std::optional<CoopPuppet::Quat>& link_rotation,
                                                           std::uint64_t now_ms, std::optional<float> nearest_m) {
    namespace proto = coop::protocol;
    if (!link_position || !Finite(*link_position)) {
        return std::nullopt;
    }
    proto::NaviSample m;
    if (navi.present && Finite(navi.position) && Finite(navi.rotation)) {
        // Her place and turn in our Link's own frame: the others turn them with our puppet, so she stays where
        // she is beside us whatever the network delay.
        const Mat3 frame = link_rotation && Finite(*link_rotation) ? CoopPuppet::QuatToMatrix(*link_rotation)
                                                                    : kIdentity;
        m.offset = Apply(Transpose(frame), {navi.position[0] - (*link_position)[0],
                                            navi.position[1] - (*link_position)[1],
                                            navi.position[2] - (*link_position)[2]});
        m.rotation = CoopObjects::QuatOf(Mul(Transpose(frame), navi.rotation));
        if (Finite(m.offset) && Finite(m.rotation)) {
            m.flags = proto::kNaviShown;
            for (float& f : m.offset) {
                f = std::fmax(-proto::kMaxNaviOffset, std::fmin(proto::kMaxNaviOffset, f));
            }
        } else {
            m = proto::NaviSample{};  // not readable as a turn: sent as not out, never a bad message
        }
    }
    const bool changed = !sent_ || m.flags != last_.flags;
    const bool moved = Distance(*link_position, link_at_) > kStillM || Distance(m.offset, last_.offset) > kStillM;
    const std::uint64_t every = EveryMs(moved, nearest_m);
    if (!changed && now_ms < last_ms_ + every) {
        return std::nullopt;
    }
    sent_ = true;
    last_ms_ = now_ms;
    last_ = m;
    link_at_ = *link_position;
    return m;
}

std::uint64_t NaviSender::EveryMs(bool moved, std::optional<float> nearest_m) {
    const std::uint64_t base = moved ? kEveryMs : kStillEveryMs;
    if (!nearest_m || !std::isfinite(*nearest_m) || *nearest_m > kFarM) return kFarEveryMs;
    if (*nearest_m > kMidM) return std::max(base, kStillEveryMs);
    if (*nearest_m > kNearM) return std::max(base, kMidEveryMs);
    return base;
}

std::optional<float> NearestOther(const std::vector<CoopPuppet::Target>& targets, const std::optional<Vec3>& local) {
    if (!local || !Finite(*local)) return std::nullopt;
    std::optional<float> best;
    for (const CoopPuppet::Target& t : targets) {
        if (t.number == 0 || !Finite(t.position)) continue;  // the debug puppet is nobody's
        const float d = Distance(t.position, *local);
        if (!best || d < *best) best = d;
    }
    return best;
}

namespace {
std::atomic<float> g_nearest_other{-1.0f};  // < 0: none
}  // namespace

void SetNearestOther(std::optional<float> metres) {
    g_nearest_other.store(metres ? *metres : -1.0f, std::memory_order_relaxed);
}

std::optional<float> NearestOtherM() {
    const float m = g_nearest_other.load(std::memory_order_relaxed);
    if (m < 0.0f) return std::nullopt;
    return m;
}

// ---------------------------------------------------------------- row 316: theirs, kept

void NaviSamples::Receive(const coop::protocol::NaviSample& m, std::uint64_t now_ms) {
    if (m.player_number == coop::protocol::kPlayerSelf) {
        return;  // only relayed ones name a player
    }
    std::lock_guard lock(mutex_);
    auto& kept = kept_[m.player_number];
    if (!kept.empty() && now_ms < kept.back().ms) {
        kept.clear();  // the clock went back: start afresh
    }
    kept.push_back(Kept{m, now_ms});
    while (kept.size() > kKeepMax || (kept.size() > 1 && now_ms - kept.front().ms > kKeepMs)) {
        kept.pop_front();
    }
}

void NaviSamples::Forget(std::uint8_t number) {
    std::lock_guard lock(mutex_);
    kept_.erase(number);
}

namespace {

// Between two samples: the offset straight, the turn by the shorter way (normalised), the shown flag of the nearer.
coop::protocol::NaviSample Between(const coop::protocol::NaviSample& a, const coop::protocol::NaviSample& b, float t) {
    if (a.flags != b.flags) {
        return t < 0.5f ? a : b;  // put away or out: no place between
    }
    coop::protocol::NaviSample m = b;
    for (std::size_t i = 0; i < 3; ++i) m.offset[i] = a.offset[i] + (b.offset[i] - a.offset[i]) * t;
    const float dot = a.rotation[0] * b.rotation[0] + a.rotation[1] * b.rotation[1] + a.rotation[2] * b.rotation[2] +
                      a.rotation[3] * b.rotation[3];
    const float sign = dot < 0.0f ? -1.0f : 1.0f;
    float len2 = 0.0f;
    for (std::size_t i = 0; i < 4; ++i) {
        m.rotation[i] = a.rotation[i] + (sign * b.rotation[i] - a.rotation[i]) * t;
        len2 += m.rotation[i] * m.rotation[i];
    }
    if (!(len2 > 1e-12f) || !std::isfinite(len2)) return t < 0.5f ? a : b;
    const float inv = 1.0f / std::sqrt(len2);
    for (float& f : m.rotation) f *= inv;
    return m;
}

} // namespace

std::map<std::uint8_t, coop::protocol::NaviSample> NaviSamples::Fresh(std::uint64_t now_ms, const DelayMs& delay) const {
    std::map<std::uint8_t, coop::protocol::NaviSample> out;
    std::lock_guard lock(mutex_);
    for (const auto& [number, kept] : kept_) {
        if (kept.empty() || now_ms >= kept.back().ms + kStaleMs) {
            continue;
        }
        const std::uint64_t late = delay ? delay(number) : 0;
        const std::uint64_t at = now_ms > late ? now_ms - late : 0;
        if (at >= kept.back().ms) {
            out.emplace(number, kept.back().m);
            continue;
        }
        if (at <= kept.front().ms) {
            out.emplace(number, kept.front().m);
            continue;
        }
        // The first one after `at`, and the one before it.
        const auto after = std::upper_bound(kept.begin(), kept.end(), at,
                                            [](std::uint64_t x, const Kept& k) { return x < k.ms; });
        const auto before = std::prev(after);
        const std::uint64_t span = after->ms - before->ms;
        const float t = span == 0 ? 1.0f : static_cast<float>(at - before->ms) / static_cast<float>(span);
        out.emplace(number, Between(before->m, after->m, t));
    }
    return out;
}

Vec3 Follower::SampledGoal(const CoopPuppet::Target& puppet, const coop::protocol::NaviSample& m) {
    const Vec3 d = Apply(puppet.rotation, m.offset);
    return {puppet.position[0] + d[0], puppet.position[1] + d[1], puppet.position[2] + d[2]};
}

CoopPuppet::Mat3 Follower::SampledTurn(const CoopPuppet::Target& puppet, const coop::protocol::NaviSample& m) {
    return Mul(puppet.rotation, CoopObjects::MatOf(m.rotation));
}

void Follower::Call(std::uint8_t number, std::uint64_t now_ms) {
    calls_[number] = now_ms + settings_.call_ms;
}

bool Follower::Calling(std::uint8_t number, std::uint64_t now_ms) const {
    const auto it = calls_.find(number);
    return it != calls_.end() && now_ms < it->second;
}

Vec3 Follower::Goal(const CoopPuppet::Target& puppet, float t, std::uint8_t number, bool calling) const {
    // Each player's fairy is a little out of step with the others.
    const float phase = static_cast<float>(number) * 1.7f;
    Vec3 local = calling ? settings_.call_offset : settings_.offset;
    const std::string_view actor = puppet.actor;
    // CoopPuppet_Adult, or a tunic colour of it (CoopPuppet_Adult_Red).
    if (actor.size() >= 6 && (actor.substr(actor.size() - 6) == "_Adult" ||
                              actor.find("_Adult_") != std::string_view::npos)) {
        for (float& v : local) {
            v *= settings_.adult_scale;
        }
    }
    local[0] += settings_.circle * std::cos(kTwoPi * settings_.circle_hz * t + phase);
    local[2] += settings_.circle * std::sin(kTwoPi * settings_.circle_hz * t + phase);
    local[1] += calling ? settings_.call_bob * std::sin(kTwoPi * settings_.call_bob_hz * t + phase)
                        : settings_.bob * std::sin(kTwoPi * settings_.bob_hz * t + phase);
    const auto& m = puppet.rotation;  // rows
    Vec3 out = puppet.position;
    for (int i = 0; i < 3; ++i) {
        out[i] += m[i * 3 + 0] * local[0] + m[i * 3 + 1] * local[1] + m[i * 3 + 2] * local[2];
    }
    return out;
}

CoopPuppet::Input Follower::Follow(const CoopPuppet::Input& puppets, std::uint64_t now_ms,
                                   std::uint32_t live, const std::optional<Vec3>& local,
                                   const std::map<std::uint8_t, coop::protocol::NaviSample>& navis,
                                   const OnPlayer& on_player) {
    CoopPuppet::Input out;
    out.main_base = puppets.main_base;
    out.scene = puppets.scene;
    SetNearestOther(NearestOther(puppets.targets, local));  // build-sync-net-lanes-0144 P3: ShareNavi's rate
    // The puppets' wait for the drawing after a load: a fairy made during the
    // loading screen is refused or never drawn (issue 93), so she waits too.
    out.camera = puppets.camera;
    out.drawn_since_ms = puppets.drawn_since_ms;
    out.settle_ms = puppets.settle_ms;
    out.link_gate = puppets.link_gate;   // fix-charsel-black-screen-0144: she waits for our Link as they do
    if (puppets.scene != scene_) {
        scene_ = puppets.scene;
        tracks_.clear();
        rooms_.Clear();
        room_parked_.clear();
        live_ms_.clear();
        held_kept_.clear();
        held_until_.clear();
    }
    // Rooms, if this scene is a dungeon the table knows (issue 145). Every
    // player is tracked each frame, so no kept room goes stale.
    const bool rooms = settings_.rooms && rooms_.table().Has(puppets.scene);
    std::optional<int> our_room;
    if (rooms && local) {
        our_room = rooms_.Update(kLocalKey, puppets.scene, *local);
    } else {
        rooms_.Forget(kLocalKey);
    }
    // fix-527-boss K2: published for coop_objects (Sync::SetOurRoom); -1 when rooms are off or the scene unknown.
    CoopObjects::TheOurRoom().store(our_room ? *our_room : -1);
    rooms_.ForgetUnless([&](std::uint32_t key) {
        if (key == kLocalKey) return true;
        return std::any_of(puppets.targets.begin(), puppets.targets.end(),
                           [&](const CoopPuppet::Target& t) { return t.number == key; });
    });
    const float t = static_cast<float>(now_ms % 3600000ULL) / 1000.0f;
    std::map<std::uint8_t, Track> kept;
    for (auto it = calls_.begin(); it != calls_.end();) {
        it = now_ms < it->second ? std::next(it) : calls_.erase(it);  // a call over
    }
    for (const auto& planned : puppets.targets) {
        // carry-fable: a player whose copy our Link holds is drawn in our Link's hands (left to the game), not at the
        // planner's target: her fairy goes beside the copy as the game has it (SetHeldPlace).
        CoopPuppet::Target in_hands;
        const CoopPuppet::Target* shown = &planned;
        // Row 482: carried by anyone (SetHeld), or in our Link's hands (a held place).
        bool held = held_ && held_(planned.number);
        std::optional<Vec3> held_at = held_place_ ? held_place_(planned.number) : std::nullopt;
        if (held_at) {
            held = true;
            held_kept_[planned.number] = Track{*held_at, now_ms};
        } else if (const auto kept_at = held_kept_.find(planned.number); kept_at != held_kept_.end()) {
            // Row 482 F3: the held place lost for a moment (GamePlaces drops a copy older than 250 ms) while still
            // held: the last one, up to kHeldKeepMs, never the far planner place for a frame.
            if (held && now_ms >= kept_at->second.ms && now_ms - kept_at->second.ms <= kHeldKeepMs) {
                held_at = kept_at->second.at;
            } else {
                held_kept_.erase(kept_at);
            }
        }
        if (held_at) {
            in_hands = planned;
            in_hands.position = *held_at;
            shown = &in_hands;
        }
        // Row 482 F4: after a hold (let go, thrown) she stays on Goal + easing kAfterHeldMs, while their Navi catches
        // up with their Link in their game.
        if (held) {
            held_until_[planned.number] = now_ms + kAfterHeldMs;
        } else if (const auto until = held_until_.find(planned.number); until != held_until_.end()) {
            if (now_ms < until->second) {
                held = true;
            } else {
                held_until_.erase(until);
            }
        }
        if (log_) {
            const auto was = held_logged_.find(planned.number);
            if ((was == held_logged_.end() && held) || (was != held_logged_.end() && was->second != held)) {
                log_(held ? "P" + std::to_string(planned.number) +
                                " is held: their Navi by the shoulder of the copy as shown here, eased"
                          : "P" + std::to_string(planned.number) + " no longer held: their Navi placed as before");
            }
        }
        held_logged_[planned.number] = held;
        const CoopPuppet::Target& p = *shown;
        const bool calling = Calling(p.number, now_ms);
        if (calling && log_ && called_logged_.insert(p.number).second) {
            log_("call: P" + std::to_string(p.number) + "'s Navi flies up over their head");
        } else if (!calling) {
            called_logged_.erase(p.number);
        }
        // Row 316: her player's game says where she is (a call still flies her up over their head).
        const auto navi = navis.find(p.number);
        const bool sampled = navi != navis.end() && !calling && !held;  // row 482: never while held
        // The log: her first sample, and each change after it. A player who never sent one (an older build or
        // server, or a load not over yet) is the shoulder place as before, said nothing about.
        if (!calling && !held) {
            const auto was = sampled_logged_.find(p.number);
            const bool first = was == sampled_logged_.end();
            if ((first && sampled) || (!first && was->second != sampled)) {
                if (log_) {
                    log_(sampled ? "P" + std::to_string(p.number) + "'s Navi placed from their game (NAVI_SAMPLE)"
                                 : "no fresh NAVI_SAMPLE from P" + std::to_string(p.number) +
                                       " for 0.6 s: their Navi hovers by the shoulder");
                }
            }
            sampled_logged_[p.number] = sampled;
        }
        // design-navi-target phase 2: her player's Navi is locked on a player: over that player's body as shown
        // here (their game measured her place from it), not beside her own player's puppet. A call comes first.
        std::optional<Vec3> over;
        const auto on = on_player.find(p.number);
        if (held) {
            // Row 482: never over a player while held (their game auto-targets the carrier, on and off).
        } else if (on != on_player.end() && !calling) {
            over = on->second.second;
            const std::pair<std::uint8_t, bool> now_over{on->second.first, over.has_value()};
            const auto was = over_logged_.find(p.number);
            if ((was == over_logged_.end() || was->second != now_over) && log_) {
                log_(over ? "P" + std::to_string(p.number) + "'s Navi over P" + std::to_string(now_over.first) +
                                "'s head as shown here (NAVI_STATE target)"
                          : "P" + std::to_string(p.number) + "'s Navi is on P" + std::to_string(now_over.first) +
                                ", whose body has no place here: placed from NAVI_SAMPLE");
            }
            over_logged_[p.number] = now_over;
        } else if (over_logged_.erase(p.number) != 0 && log_ && !calling) {
            log_("P" + std::to_string(p.number) + "'s Navi let go of the player: placed from NAVI_SAMPLE again");
        }
        const Vec3 goal = over ? *over : sampled ? SampledGoal(p, navi->second) : Goal(p, t, p.number, calling);
        Track track{goal, now_ms};
        // A sampled place is already where she trails in her own game: drawn there, at the puppet as it is now. Her
        // place over a player closes at follow_rate (the step from her sampled place, and each NAVI_STATE's lag).
        if (const auto it = tracks_.find(p.number); (over || !sampled) && it != tracks_.end()) {
            const Track& was = it->second;
            const float dt =
                now_ms > was.ms ? static_cast<float>(now_ms - was.ms) / 1000.0f : 0.0f;
            if (Distance(was.at, goal) <= settings_.snap) {
                const float k = 1.0f - std::exp(-settings_.follow_rate * std::min(dt, 0.5f));
                for (int i = 0; i < 3; ++i) {
                    track.at[i] = was.at[i] + (goal[i] - was.at[i]) * k;
                }
            }
        }
        kept[p.number] = track;
        CoopPuppet::Target f;
        f.number = p.number;
        f.actor = FairyActorFor(settings_, settings_.copy_of ? settings_.copy_of(p.number) : std::nullopt);
        // fix-fairy-no-pack-0142: her copy refused for good here: the game's own fairy, said once per player.
        if (settings_.look_copies > 0 && f.actor == settings_.actor && settings_.copies_off &&
            settings_.copies_off() && plain_said_.insert(p.number).second && log_) {
            log_("P" + std::to_string(p.number) + "'s fairy is the game's own " + settings_.actor +
                 " (the game's Navi colours): the game does not make the puppet pack's copies of her here");
        }
        f.position = track.at;
        f.rotation = sampled ? SampledTurn(p, navi->second) : p.rotation;
        f.show = p.show;  // hidden, held or shown with her puppet
        f.why = p.why;
        // Row 316: their Navi is not out (a cutscene, the C-up view, no Navi yet): neither is ours of them.
        if (sampled && (navi->second.flags & coop::protocol::kNaviShown) == 0 && f.show != CoopPuppet::Show::hide) {
            f.show = CoopPuppet::Show::hide;
            f.why = "her player's Navi is not out";
        }
        // Issue 145: never without her puppet. Placed from the puppet's
        // current spot either way (parked under it), so she shows there
        // when she may.
        // Row 395: her player's body made again (the stand-in donor deleted and made anew, ~170 ms in the owner's
        // rc4 log) is not her puppet gone: while it is still wanted shown she stays out for remake_hold_ms after its
        // last live frame, not hidden and shown again (the blink). A plan's hide ends the hold at once.
        const bool body_live = p.number < 32 && (live >> p.number & 1u) != 0;
        if (p.show == CoopPuppet::Show::hide) {
            live_ms_.erase(p.number);
        } else if (body_live) {
            live_ms_[p.number] = now_ms;
        }
        const auto last_live = live_ms_.find(p.number);
        const bool remade = !body_live && last_live != live_ms_.end() && now_ms >= last_live->second &&
                            now_ms - last_live->second <= settings_.remake_hold_ms;
        if (p.show != CoopPuppet::Show::hide && !body_live && !remade) {
            f.show = CoopPuppet::Show::hide;
            f.why = "her puppet is not shown";
        }
        // Issue 145: only in our room. Testers saw a far player's Navi glow
        // alone in their room (the puppet there, live, was not seen: the game
        // seems not to draw it in a room it has not loaded, but draws her).
        std::optional<int> their_room;
        if (rooms) {
            their_room = rooms_.Update(p.number, puppets.scene, p.position);
        }
        const bool other_room = our_room && their_room && *their_room != *our_room &&
                                Distance(*local, p.position) > settings_.room_near;
        const bool room_hide = other_room && f.show != CoopPuppet::Show::hide;
        if (room_hide) {
            f.show = CoopPuppet::Show::hide;
            f.why = "her player is in another room";
        }
        bool& was_parked = room_parked_[p.number];
        if (room_hide != was_parked && log_) {
            const auto name = [](const std::optional<int>& r) {
                return r ? std::to_string(*r) : std::string("?");
            };
            log_("rooms: P" + std::to_string(p.number) + " in room " + name(their_room) +
                 ", we in room " + name(our_room) + ": " +
                 (room_hide ? "Navi parked" : "no longer parked for the room"));
        }
        was_parked = room_hide;
        out.targets.push_back(std::move(f));
    }
    tracks_ = std::move(kept);
    for (auto it = room_parked_.begin(); it != room_parked_.end();) {
        it = tracks_.count(it->first) != 0 ? std::next(it) : room_parked_.erase(it);
    }
    for (auto it = live_ms_.begin(); it != live_ms_.end();) {   // (row 395: players gone)
        it = tracks_.count(it->first) != 0 ? std::next(it) : live_ms_.erase(it);
    }
    for (auto it = sampled_logged_.begin(); it != sampled_logged_.end();) {
        it = tracks_.count(it->first) != 0 ? std::next(it) : sampled_logged_.erase(it);
    }
    return out;
}

namespace {

template <typename T>
bool ReadValue(CoopPuppet::Guest& guest, std::uint64_t at, T& out) {
    return at != 0 && guest.Read(at, &out, sizeof(T));
}

bool NameIs(CoopPuppet::Guest& guest, std::uint64_t actor, std::string_view name) {
    std::uint64_t text = 0;
    std::array<char, 64> buf{};
    if (name.size() >= buf.size() || !ReadValue(guest, actor + addr::kActorName, text) ||
        !guest.Read(text, buf.data(), name.size() + 1)) {
        return false;
    }
    return std::string_view(buf.data(), name.size()) == name && buf[name.size()] == '\0';
}

bool Present(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint32_t state = 0;
    return ReadValue(guest, actor + addr::kActorState, state) && state == addr::kStatePresent;
}

std::string Hex(std::uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%#llx", static_cast<unsigned long long>(v));
    return buf;
}

} // namespace

std::uint64_t FindActor(CoopPuppet::Guest& guest, std::uint64_t main_base, std::string_view name) {
    return WalkActors(guest, main_base, [&](std::uint64_t actor) {
        return Present(guest, actor) && NameIs(guest, actor, name);
    });
}

bool ActorPresent(CoopPuppet::Guest& guest, std::uint64_t actor) {
    return Present(guest, actor);
}

bool ActorNamed(CoopPuppet::Guest& guest, std::uint64_t actor, std::string_view name) {
    return NameIs(guest, actor, name);
}

IdActor::Got IdActor::Find(CoopPuppet::Guest& guest, std::uint64_t main_base, std::uint32_t id, std::uint64_t frame,
                           std::uint64_t every) {
    std::uint32_t now = CoopFormAnchor::addr::kNoLock;
    if (actor_ != 0 && id_ == id && Present(guest, actor_) &&
        guest.Read(actor_ + CoopFormAnchor::addr::kActorId, &now, sizeof now) && now == id) {
        return {actor_, false};  // (kept)
    }
    if (id_ != id || actor_ != 0 || (every != 0 && frame % every == 0)) {
        id_ = id;
        actor_ = WalkActors(guest, main_base, [&guest, id](std::uint64_t a) {
            std::uint32_t v = CoopFormAnchor::addr::kNoLock;
            return guest.Read(a + CoopFormAnchor::addr::kActorId, &v, sizeof v) && v == id;
        });
        return {actor_, true};
    }
    return {actor_, false};
}

std::uint64_t WalkActors(CoopPuppet::Guest& guest, std::uint64_t main_base,
                         const std::function<bool(std::uint64_t actor)>& visit) {
    std::uint64_t manager = 0, lists = 0;
    if (main_base == 0 || !ReadValue(guest, main_base + addr::kManagerPtr, manager) ||
        !ReadValue(guest, manager + addr::kLists, lists) || lists == 0) {
        return 0;
    }
    const std::uint64_t head = lists + addr::kListHead;
    std::uint64_t node = 0;
    if (!ReadValue(guest, head, node)) {
        return 0;
    }
    for (std::size_t walked = 0; node != 0 && node != head && walked < addr::kMaxWalk; ++walked) {
        std::uint64_t owner = 0;
        if (ReadValue(guest, node + addr::kNodeOwner, owner) && owner != 0 &&
            owner + addr::kActorNode == node && visit(owner)) {
            return owner;
        }
        if (!ReadValue(guest, node, node)) {
            return 0;
        }
    }
    return 0;
}

bool Wings::StillNavi(CoopPuppet::Guest& guest) {
    return navi_ != 0 && Present(guest, navi_) && NameIs(guest, navi_, source_);
}

void Wings::Frame(CoopPuppet::Guest& guest, std::uint64_t main_base,
                  const std::vector<std::pair<std::uint8_t, std::uint64_t>>& fairies, std::uint64_t now_ms) {
    if (main_base == 0 || fairies.empty()) {
        return;
    }
    if (notes_.size() > 16) {
        notes_.clear();  // fairies come and go; a fresh map logs each again once
    }
    const auto note = [this](std::uint64_t fairy, const std::string& line) {
        std::string& last = notes_[fairy];
        if (line != last) {
            last = line;
            Say("wings: fairy " + Hex(fairy) + " " + line);
        }
    };
    // Row 316: her player's own Navi pose first; the rest take the local Navi's beat.
    std::vector<std::uint64_t> fallback;
    for (const auto& [number, fairy] : fairies) {
        if (fairy == 0) {
            continue;
        }
        if (CoopPose::WriteNavi(guest, number, fairy, now_ms)) {
            ++theirs_;
            note(fairy, "in P" + std::to_string(number) + "'s own Navi pose (from their game)");
        } else {
            fallback.push_back(fairy);
        }
    }
    if (fallback.empty()) {
        return;
    }
    if (navi_ != 0 && !StillNavi(guest)) {
        Say("wings: " + source_ + " " + Hex(navi_) + " gone");
        navi_ = 0;
    }
    if (navi_ == 0) {
        if (searched_ && now_ms - std::min(now_ms, search_ms_) < kSearchMs) {
            return;
        }
        searched_ = true;
        search_ms_ = now_ms;
        navi_ = FindActor(guest, main_base, source_);
        if (navi_ == 0) {
            return;
        }
        Say("wings: copying " + source_ + " " + Hex(navi_) + " onto the fairies");
    }
    for (const std::uint64_t fairy : fallback) {
        std::string why;
        const bool copied = CoopPose::CopySkeleton(guest, navi_, fairy, &why);
        if (copied) {
            ++copies_;
        }
        note(fairy, (copied ? "copied " : "not copied: ") + why);
    }
}

} // namespace CoopFairy

#ifdef LICHII_COOP

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

#include <fmt/format.h>

#include "common/fs/path_util.h"
#include "coop_pack_dir.h"
#include "common/logging.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop/presence/presence.hpp"
#include "core/core.h"
#include "core/memory.h"
#include "coop_emote_game.h"
#include "coop_form_copies_game.h"
#include "coop_navi_probe.h"
#include "coop_navi_state.h"
#include "coop_ocarina_sound.h"
#include "coop_show_delay.h"
#include "coop_core_switches.h"
#include "coop_svc.h"
#include "coop_link_sound.h"
#include "coop_look_share.h"
#include "coop_puppet_config.h"
#include "coop_pvp_native.h"

namespace CoopFairy {

namespace {

// fix-form-copy-tag-marker-0143: where player `n`'s body is shown here for a Navi on them (the Navi state's anchor on
// every screen): their live form copy's place while it is live (their Link bodies are hidden then: before, a Navi on a
// formed player found no body and kept her own place, or the stale Link place for kShownFreshMs), else
// CoopPuppet::ShownBodyPlace as before.
std::optional<std::array<float, 3>> BodyPlaceOf(std::uint8_t n) {
    if (const auto c = CoopFormCopiesGame::ShownCopyOf(n)) {
        return c->place;
    }
    return CoopPuppet::ShownBodyPlace(n);
}

std::string Env(const char* name) {
#ifdef _MSC_VER
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return {};
    }
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

bool EnvOn(const char* name) {
    const auto v = Env(name);
    return !v.empty() && v != "0";
}

// The dungeon room table the puppet pack made from this player's game
// (coop_rooms.txt in a mod folder under load/<title id>, as coop_puppet.json;
// issue 145). None: no room rule.
CoopRooms::Table LoadRooms() {
    std::vector<CoopRooms::Point> points;
    int bad_all = 0;
    std::error_code ec;
    const auto title = CoopPackDir::ModsDir();
    // ++ with an error_code: a folder gone or denied mid-scan ends the scan instead of throwing.
    for (std::filesystem::directory_iterator it(title, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& mod = *it;
        std::ifstream in(mod.path() / "coop_rooms.txt", std::ios::binary);
        if (!in) {
            continue;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        int bad = 0;
        auto more = CoopRooms::Parse(text, &bad);
        bad_all += bad;
        points.insert(points.end(), std::make_move_iterator(more.begin()),
                      std::make_move_iterator(more.end()));
    }
    CoopRooms::Table table(std::move(points));
    if (table.empty()) {
        LOG_INFO(Core, "coop: no room table, make the puppet pack again (a far player's Navi may show in your dungeon room)");
    } else {
        LOG_INFO(Core, "coop: room table: {} placements{}", table.size(),
                 bad_all ? ", " + std::to_string(bad_all) + " bad lines skipped" : std::string());
    }
    return table;
}

struct NaviShare;
NaviShare& TheShare();
std::uint64_t SteadyMs();
std::optional<CoopPuppet::Call> NaviStateStep(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                              const std::vector<CoopNaviState::Applier::Fairy>& live,
                                              std::uint64_t main_base);

struct Glue {
    bool on = false;
    std::unique_ptr<CoopPuppet::Director> director;
    std::unique_ptr<CoopPuppet::Planner> planner;  // the present thread only
    std::unique_ptr<Follower> follower;            // the present thread only
    std::unique_ptr<Wings> wings;                  // the calc thread only
    std::atomic<std::uint64_t> main_base{0};       // as last published
    // Row 316 probe (coop_navi_probe.h): our Npc_Navi as last found, the calc thread only.
    std::uint64_t probe_navi = 0;
    std::uint64_t probe_ms = 0;
    std::uint64_t probe_search_ms = 0;
    std::uint64_t probe_frames = 0;
    std::uint64_t red_ms = 0;
    bool navi_state_started = false;  // this frame's NaviStateStep began (the calc thread)
    std::uint64_t proof_ms = 0;       // fix-owner5b-u6: the last fairy proof line (the calc thread)
    bool navi_state_call = false;     // the call in flight is NaviStateStep's

    // Row 316 (Status_Red): the calc thread, at a frame's start, every CoopLinkSound::kTrackEveryMs: whether our own
    // Navi (CoopPose::OurNavi, 0 while put away) plays her red on an AS slot (the game's OneShotASPlay of
    // Mat_Status_Red on her MaterialAnim partial at low life); CoopLinkSound sends it to the others as her key.
    void NoteNaviRed(CoopPuppet::Guest& guest, std::uint64_t now_ms) {
        if (red_ms != 0 && now_ms - std::min(now_ms, red_ms) < CoopLinkSound::kTrackEveryMs) {
            return;
        }
        red_ms = now_ms;
        bool red = false;
        if (const std::uint64_t navi = CoopPose::OurNavi(); navi != 0) {
            for (const auto& slot : CoopNaviProbe::ReadActor(guest, navi).slots) {
                red = red || CoopLinkSound::IsNaviRed(slot.name);
            }
        }
        CoopLinkSound::NoteOurNaviRed(red, now_ms);
    }

    // The calc thread, at a frame's start: our Navi and the live fairies, read only, for the bridge's `navi` member.
    // Only after a bridge `state` asked (CoopNaviProbe::Wanted), at most every kEveryMs; the Navi re-looked for at most
    // every Wings::kSearchMs while not found. She is kept while the actor still has her name (present or not: P3).
    void ProbeNavi(CoopPuppet::Guest& guest, std::uint64_t now_ms) {
        const std::uint64_t base = main_base.load();
        if (!CoopNaviProbe::Wanted() || base == 0 ||
            (probe_ms != 0 && now_ms - std::min(now_ms, probe_ms) < CoopNaviProbe::kEveryMs)) {
            return;
        }
        probe_ms = now_ms;
        if (probe_navi != 0 && !ActorNamed(guest, probe_navi, "Npc_Navi")) {
            probe_navi = 0;
        }
        if (probe_navi == 0 && now_ms - std::min(now_ms, probe_search_ms) >= Wings::kSearchMs) {
            probe_search_ms = now_ms;
            probe_navi = FindActor(guest, base, "Npc_Navi");
        }
        CoopNaviProbe::Sample s;
        s.ms = now_ms;
        s.frames = ++probe_frames;
        s.navi = CoopNaviProbe::ReadActor(guest, probe_navi);
        for (const auto& slot : director->Slots()) {
            if (slot.phase == CoopPuppet::Phase::live && slot.actor != 0) {
                s.fairies.push_back(CoopNaviProbe::ReadActor(guest, slot.actor, slot.number));
            }
        }
        CoopNaviProbe::Store(std::move(s));
    }

    // fix-owner5b-u6 (owner5b symptom 4, "P2 has no fairy"): every kProofEveryMs, one line per live fairy: where the
    // game has her (her actor's place), where her player's body is drawn here (CoopPuppet::ShownBodyPlace), the show
    // her director acts on, and whether the game draws her (her actor's visible bits, the same two bits a parked real
    // Player has cleared: Director::NativeHide). Read only. Her director never runs NativeHide (only a native slot
    // does), so a 'drawn no' or a 'far' here is the cause to follow, not the parked real Player.
    static constexpr std::uint64_t kProofEveryMs = 5000;
    static constexpr std::uint32_t kVisibleBits = 0x800000u | 0x10000u;  // (Director::kNativeHideBits)
    static constexpr std::uint64_t kActorFlags = 0x4AC;                  // (CoopCharColours::kActorFlags)
    static constexpr float kProofFarM = 3.0f;
    void ProofFairies(CoopPuppet::Guest& guest, std::uint64_t now_ms) {
        if (proof_ms != 0 && now_ms - std::min(now_ms, proof_ms) < kProofEveryMs) return;
        proof_ms = now_ms;
        const auto xyz = [](const Vec3& v) { return fmt::format("({:.2f}, {:.2f}, {:.2f})", v[0], v[1], v[2]); };
        for (const auto& slot : director->Slots()) {
            if (slot.phase != CoopPuppet::Phase::live || slot.actor == 0) continue;
            const std::uint8_t player = CoopPuppet::PlayerOf(slot.number);
            Vec3 at{};
            const bool at_ok = ReadValue(guest, slot.actor + CoopPuppet::addr::kActorPosition, at);
            std::uint32_t flags = 0;
            const bool flags_ok = ReadValue(guest, slot.actor + kActorFlags, flags);
            const std::optional<Vec3> body = BodyPlaceOf(player);
            const char* show = slot.shown == CoopPuppet::Show::show   ? "show"
                               : slot.shown == CoopPuppet::Show::hold ? "hold"
                                                                      : "hide";
            const bool drawn = flags_ok && (flags & kVisibleBits) == kVisibleBits;
            const bool far = at_ok && body && Distance(at, *body) > kProofFarM;
            // fix-navi-puppet-frozen-0144: her actor's state when the game does not run her (not drawn by the director
            // then, Director's live step; before, she hung where she was with 'show' here).
            std::uint32_t state = 0;
            const bool state_ok = ReadValue(guest, slot.actor + CoopPuppet::addr::kActorState, state);
            const std::string run = !state_ok                                 ? std::string(", state not read")
                                    : state != CoopPuppet::addr::kStatePresent ? fmt::format(", not run by the game: state {}", state)
                                                                               : std::string();
            LOG_INFO(Core, "fairy coop: P{} fairy at {}, body at {}, drawn {} (visible bits {:#x} of {:#x}, show {}{}{}){}",
                     player, at_ok ? xyz(at) : std::string("(unread)"), body ? xyz(*body) : std::string("(none shown)"),
                     flags_ok ? (drawn ? "yes" : "no") : "unread", flags & kVisibleBits, kVisibleBits, show,
                     slot.number != player ? fmt::format(", slot {}", slot.number) : std::string(), run,
                     far ? fmt::format(": {:.1f} m from the body", Distance(at, *body)) : std::string());
        }
    }

    Glue() {
        // The cave is there only with the puppets; the fairy follows them.
        const bool puppets = CoopCoreSwitches::Puppets() || EnvOn("LICHII_COOP_DEBUG_PUPPET");
        if (!puppets || Env("LICHII_COOP_FAIRY") == "0") {
            LOG_INFO(Core, "coop: fairies off");
            return;
        }
        Settings settings;
        if (const auto actor = Env("LICHII_COOP_FAIRY_ACTOR"); !actor.empty()) {
            settings.actor = actor;
        }
        // Row 316: the pack's copies of her actor, each painted in its player's Navi colours (CoopLookShare).
        // fix-fairy-no-pack-0142: no pack where the game reads it: its copies cannot be made, so never asked for (a
        // manifest elsewhere under the mods folder still lists them).
        const std::string pack_missing = CoopPackDir::PackMissingWhy();
        if (const CoopPuppet::LookItems look = CoopPuppetConfig::LookItems();
            pack_missing.empty() &&
            std::find(look.actors.begin(), look.actors.end(), settings.actor) != look.actors.end()) {
            settings.look_copies = look.copies;
            settings.look_neutral = look.neutral;
            settings.copy_of = [](std::uint8_t number) { return CoopLookShare::CopyOf(number); };
        }
        settings.rooms = Env("LICHII_COOP_FAIRY_ROOMS") != "0";  // issue 145
        // The same plan as the puppets' (CoopSvc's ConfigurePuppets); the
        // actor name is not used, the fairy has its own.
        CoopPuppet::PlannerSettings puppet_settings;
        puppet_settings.debug = EnvOn("LICHII_COOP_TEST_PUPPET");
        LOG_INFO(Core, "coop: fairies on, actor {}{}, rooms {}", settings.actor,
                 settings.look_copies > 0 ? fmt::format(" (her player's copy of {}, neutral {})", settings.look_copies,
                                                        settings.look_neutral)
                                          : !pack_missing.empty() ? std::string(" (no puppet pack: the game's own fairy, the game's colours)")
                                          : std::string(" (no copies in the pack: the game's colours)"),
                 settings.rooms ? "on" : "off");
        director = std::make_unique<CoopPuppet::Director>(
            [](const std::string& line) { LOG_INFO(Core, "fairy {}", line); },
            EnvOn("LICHII_COOP_DEBUG_PUPPET"));
        director->SetCreateGate(CoopCreateGate::Shared());  // fix-create-oom-crash-0144: the puppets' gate (one per scene)
        // Navi has a physics body: a plain write of her place is undone.
        director->SetMatrixCall(true);
        director->SetRefusedWhy(pack_missing);  // fix-fairy-no-pack-0142: a refusal names it, no guess
        director->SetAfterLift(false);  // sweep-fix-a A1: never lifted; no remake of Navi after her player's lift
        CoopPuppet::SetFairyOf(&FairyActor);  // row 316: the puppets' director plays their Navi's effects on her
        planner = std::make_unique<CoopPuppet::Planner>(puppet_settings);
        if (settings.look_copies > 0) {
            settings.copies_off = [this] { return director && director->LookCopiesOff(); };  // fix-fairy-no-pack-0142
        }
        CoopRooms::Table rooms = settings.rooms ? LoadRooms() : CoopRooms::Table{};
        follower = std::make_unique<Follower>(
            std::move(settings), std::move(rooms),
            [](const std::string& line) { LOG_INFO(Core, "fairy coop: {}", line); });
        // carry-fable: the fairy of a player whose copy our Link holds stays beside that copy, in our Link's hands
        // (the place the game has it: CoopPuppet::GamePlaces, the copy our Link's lift holds: GameHolds).
        follower->SetHeldPlace([](std::uint8_t number) -> std::optional<Vec3> {
            if (number == 0 || CoopPuppet::GameHolds() != number) return std::nullopt;
            for (const auto& place : CoopPuppet::GamePlaces()) {
                if (place.number == number && place.game) return place.game;
            }
            return std::nullopt;
        });
        // Row 482: carried by anyone: the lift's carried mask (CoopLiftPlayer::ShowLifts -> CoopPose::SetAsShown, a
        // third player's carry included) or the copy our Link's lift holds (GameHolds). Both any thread.
        follower->SetHeld([](std::uint8_t number) {
            return number != 0 && (CoopPose::AsShown(number) || CoopPuppet::GameHolds() == number);
        });
        // LICHII_COOP_FAIRY_WINGS=0: no wing beat (the fairies hang still).
        if (Env("LICHII_COOP_FAIRY_WINGS") != "0") {
            wings = std::make_unique<Wings>(
                "Npc_Navi", [](const std::string& line) { LOG_INFO(Core, "fairy {}", line); });
        }
        CoopSvc::AddCaller(kCallerOrder, [this](CoopPuppet::Guest& guest, bool after_call,
                                                std::uint64_t result, std::uint64_t now_ms) {
            // design-navi-target phase 1: after the director's calls, each fairy's Navi state is set (one call at a
            // time; the answer to one of ours goes back to NaviStateStep, not to the director).
            if (after_call && navi_state_call) {
                navi_state_call = false;
                auto call = NaviStateStep(guest, true, result, {}, main_base.load());
                navi_state_call = call.has_value();
                return call;
            }
            auto call = director->Step(guest, after_call, result, now_ms);
            if (!after_call) {
                ProbeNavi(guest, now_ms);
                NoteNaviRed(guest, now_ms);
                ProofFairies(guest, now_ms);
                navi_state_started = false;
            }
            if (!after_call && wings) {
                // The start of a frame: the director has just found its live
                // fairies, and the copy is made before any call of ours.
                std::vector<std::pair<std::uint8_t, std::uint64_t>> fairies;
                for (const auto& slot : director->Slots()) {
                    if (slot.phase == CoopPuppet::Phase::live && slot.actor != 0) {
                        fairies.emplace_back(CoopPuppet::PlayerOf(slot.number), slot.actor);
                    }
                }
                wings->Frame(guest, main_base.load(), fairies, now_ms);
            }
            if (!call && !std::exchange(navi_state_started, true)) {
                std::vector<CoopNaviState::Applier::Fairy> live;
                for (const auto& slot : director->Slots()) {
                    if (slot.phase == CoopPuppet::Phase::live && slot.actor != 0) {
                        live.push_back({CoopPuppet::PlayerOf(slot.number), slot.actor});
                    }
                }
                call = NaviStateStep(guest, false, 0, live, main_base.load());
                navi_state_call = call.has_value();
            }
            return call;
        });
        on = true;
    }
};

Glue& TheGlue() {
    static Glue glue;  // kept for the whole run: the cave holds its director
    return glue;
}

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

// Row 316: our Navi sent, theirs kept. Apart from Glue: sent and kept with the fairies off too.
struct NaviShare {
    NaviSender sender;           // the present thread
    NaviSamples samples;         // Receive: the network thread; Fresh: the present thread
    std::uint64_t navi = 0;      // our Npc_Navi as last found (the present thread)
    std::uint64_t search_ms = 0;
    bool searched = false;
    std::optional<bool> logged_out;  // her out / not out, as last logged
    // design-navi-target phase 1: her look state (XLink properties), sent as NAVI_STATE; theirs kept.
    CoopNaviState::Sender state_sender;  // the present thread
    CoopNaviState::States states;        // Receive: the network thread; Fresh: the calc thread
    std::uint64_t state_navi = 0;        // the Npc_Navi `state_index` was found on
    std::uint64_t state_search_ms = 0;
    std::array<std::optional<std::int32_t>, CoopNaviState::kProps> state_index{};
    std::optional<CoopNaviState::State> logged_state;
    std::uint8_t logged_no_body = 0;  // phase 2: the locked player whose body had no shown place, as last logged
    CoopNaviState::OwnLog own_log;    // design-row481 P2-1: the 'navi own:' line
    // OwnNaviAttention: 0x100 | type while in a session and read, 0 otherwise (written by the present thread).
    std::atomic<std::uint32_t> own_type{0};
    // design-fix-493-2 phase 1 (review-0140-n C1): our Navi's LockingOn read with NO session check, for the forms.
    // OwnLockingOn: 0x100 | (value != 0) when read this frame, 0 otherwise (written by the present thread).
    std::uint64_t lock_navi = 0;  // the Npc_Navi `lock_index` was found on
    std::uint64_t lock_search_ms = 0;
    std::optional<std::int32_t> lock_index;
    std::atomic<std::uint32_t> own_locking_on{0};
    // fix-owner5b-u6-4: our own ZL held this frame (CoopOcarinaSound::OwnPadButtons & CoopNaviState::kPadZl), for
    // CoopNaviState::HeldPlayer; written by the present thread (ShareNavi), read by the calc thread (NaviTargetNow).
    std::atomic<bool> own_zl{false};
};

// The calc thread (the fairy caller): the cave calls that set each fairy's Navi state (CoopNaviState::Applier),
// with one block of guest memory for the lookup's name and the handles.
struct NaviStateCalls {
    // The block: +0x00 the lookup's handle out, +0x08 the name pointer, +0x10 the setter's handle, names from +0x20.
    static constexpr std::size_t kOut = 0x00, kNamePtr = 0x08, kSetHandle = 0x10, kNamesAt = 0x20, kNameSize = 0x20;
    static constexpr std::size_t kBlockSize = kNamesAt + kNameSize * CoopNaviState::kProps;
    enum class Pending { none, malloc, lookup, set };
    CoopNaviState::Applier applier;
    std::uint64_t block = 0;
    std::uint64_t block_main = 0;
    bool malloc_tried = false;  // this frame
    Pending pending = Pending::none;
    CoopNaviState::Applier::Step step{};
    std::set<std::pair<std::uint8_t, std::uint64_t>> said_unusable;  // (player, actor) logged once
};

NaviStateCalls& TheStateCalls() {
    static NaviStateCalls calls;
    return calls;
}

bool NaviStateOff() {
    static const bool off = Env("LICHII_COOP_NAVI_STATE") == "0";
    return off;
}

// The xlink2 object of an actor ([[actor+0x270]+0x68]), 0 when unreadable.
std::uint64_t XLinkOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    namespace na = CoopNaviState::addr;
    std::uint64_t holder = 0, xlink = 0;
    if (actor == 0 || !guest.Read(actor + na::kActorXLinkRef, &holder, sizeof holder) || holder == 0 ||
        !guest.Read(holder + na::kXLinkObject, &xlink, sizeof xlink)) {
        return 0;
    }
    return xlink;
}

std::optional<CoopPuppet::Call> NaviStateStep(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                              const std::vector<CoopNaviState::Applier::Fairy>& live,
                                              std::uint64_t main_base) {
    using Pending = NaviStateCalls::Pending;
    using Kind = CoopNaviState::Applier::Kind;
    namespace na = CoopNaviState::addr;
    NaviStateCalls& c = TheStateCalls();
    if (after_call) {
        switch (std::exchange(c.pending, Pending::none)) {
        case Pending::malloc: {
            std::array<std::uint8_t, NaviStateCalls::kBlockSize> clean{};
            for (std::size_t i = 0; i < CoopNaviState::kProps; ++i) {
                const std::string_view name = CoopNaviState::kPropNames[i];
                std::memcpy(clean.data() + NaviStateCalls::kNamesAt + i * NaviStateCalls::kNameSize, name.data(),
                            name.size());  // (zero after it: the block is clean)
            }
            c.block = result != 0 && guest.Write(result, clean.data(), clean.size()) ? result : 0;
            LOG_INFO(Core, "coop: navi state: guest block {:#x}", c.block);
            break;
        }
        case Pending::lookup: {
            CoopNaviState::Handle h{};
            if (!guest.Read(c.block + NaviStateCalls::kOut, &h, sizeof h)) {
                c.applier.Failed(c.step);
                break;
            }
            c.applier.Looked(c.step, h);
            if (!h.Usable() && c.said_unusable.insert({c.step.number, c.step.actor}).second) {
                LOG_WARNING(Core, "coop: navi state: P{}'s fairy {:#x} has no usable property {} (index {}, flags {}): "
                            "her {} stays the game's",
                            c.step.number, c.step.actor, static_cast<int>(c.step.prop), h.index, h.flags,
                            c.step.prop == CoopNaviState::kType ? "target colour" : "lock look");
            }
            break;
        }
        case Pending::set:
            c.applier.Set(c.step);
            break;
        case Pending::none:
            return std::nullopt;
        }
    } else {
        c.malloc_tried = false;
        if (NaviStateOff() || main_base == 0) {
            c.applier.Reset();
            return std::nullopt;
        }
        if (main_base != c.block_main) {  // a new game process: the old block is not its memory
            c.block_main = main_base;
            c.block = 0;
            c.applier.Reset();
            c.said_unusable.clear();
        }
        c.applier.Frame(live, TheShare().states.Fresh(SteadyMs()));
    }
    // At most a few skips (a fairy whose xlink is unreadable this frame) before a call or nothing.
    for (int tries = 0; tries < 2 * static_cast<int>(coop::protocol::kMaxPlayers); ++tries) {
        const auto next = c.applier.Next();
        if (!next) return std::nullopt;
        if (c.block == 0) {
            if (std::exchange(c.malloc_tried, true)) return std::nullopt;  // (no memory: next frame)
            CoopPuppet::Call call;
            call.function = main_base + CoopPuppet::addr::kMalloc;
            call.x[0] = NaviStateCalls::kBlockSize;
            c.pending = Pending::malloc;
            return call;
        }
        const std::uint64_t xlink = XLinkOf(guest, next->actor);
        if (xlink == 0) {
            c.applier.Failed(*next);
            continue;
        }
        c.step = *next;
        CoopPuppet::Call call;
        call.x[0] = xlink;
        if (next->kind == Kind::lookup) {
            const std::uint64_t name =
                c.block + NaviStateCalls::kNamesAt + static_cast<std::uint64_t>(next->prop) * NaviStateCalls::kNameSize;
            const CoopNaviState::Handle unset{};
            if (!guest.Write(c.block + NaviStateCalls::kNamePtr, &name, sizeof name) ||
                !guest.Write(c.block + NaviStateCalls::kOut, &unset, sizeof unset)) {
                c.applier.Failed(*next);
                continue;
            }
            call.function = main_base + na::kLookupProperty;
            call.x[1] = c.block + NaviStateCalls::kNamePtr;
            call.x[2] = c.block + NaviStateCalls::kOut;
            c.pending = Pending::lookup;
        } else {
            if (!guest.Write(c.block + NaviStateCalls::kSetHandle, &next->handle, sizeof next->handle)) {
                c.applier.Failed(*next);
                continue;
            }
            call.function = main_base + na::kSetPropertyS32;
            call.x[1] = c.block + NaviStateCalls::kSetHandle;
            call.x[2] = static_cast<std::uint32_t>(next->value);
            c.pending = Pending::set;
        }
        return call;
    }
    return std::nullopt;
}

NaviShare& TheShare() {
    static NaviShare share;
    return share;
}

// The application memory as a CoopPuppet::Guest, read only (as coop_ride.cpp reads it on this thread).
class MemoryGuest final : public CoopPuppet::Guest {
public:
    explicit MemoryGuest(Core::Memory::Memory& memory) : memory_(memory) {}
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        if (address < 0x1000 || !memory_.IsValidVirtualAddressRange(address, size)) {
            return false;
        }
        memory_.ReadBlockUnsafe(address, out, size);
        return true;
    }
    bool Write(std::uint64_t, const void*, std::size_t) override { return false; }

private:
    Core::Memory::Memory& memory_;
};

} // namespace

void Publish(std::uint64_t main_base, const std::optional<std::string>& scene,
             const std::optional<Vec3>& position, bool local_event,
             coop::host::Session* session, std::uint64_t server_now_us) {
    Glue& glue = TheGlue();
    if (!glue.on) {
        return;
    }
    // The same remotes CoopPuppet::Publish plans from, so the plans agree.
    const std::vector<CoopPuppet::Remote> remotes = CoopPuppet::Collect(session, server_now_us);
    const auto now_ms = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
    // Calls heard since the last frame (/here): the caller's Navi is the marker.
    for (const std::uint8_t number : CoopEmote::TakeCalls()) {
        glue.follower->Call(number, now_ms);
    }
    glue.main_base.store(main_base);
    auto puppets = glue.planner->Plan(main_base, scene, position, local_event, remotes, now_ms);
    // Row 342 P3: a player shown as the enemy of their form (coop_form_copies_game.h) has no Navi here either. Their
    // Link bodies are hidden in the puppets' own plan (CoopPuppet::Publish, design-forms-native-463 P1 (b)).
    CoopPuppet::HideFormed(puppets, CoopFormCopiesGame::HideLinkOf());  // (design-forms-pvp-hit C1: all hidden)
    CoopPuppet::StampDrawing(puppets, now_ms);
    // design-navi-target phase 2: each player whose Navi is locked on a player: her place over that body as shown here.
    Follower::OnPlayer on_player;
    if (session != nullptr && !NaviStateOff()) {
        const std::uint8_t self = session->with_client([](coop::net::Client& c) { return c.player_number(); });
        const CoopNaviState::ShownPlace shown = [](std::uint8_t n) { return BodyPlaceOf(n); };
        for (const auto& [number, state] : TheShare().states.Fresh(SteadyMs())) {
            if (state.target == 0 || state.target == number) continue;
            on_player[number] = {state.target, CoopNaviState::Place(state, number, self, position, shown)};
        }
    }
    // (row 469: a player whose copy will not come here keeps their Navi at their place, beside their name tag)
    glue.director->SetInput(glue.follower->Follow(puppets, now_ms,
                                                  CoopPuppet::LivePuppets() | CoopPuppet::NoCopyPuppets(), position,
                                                  TheShare().samples.Fresh(SteadyMs(), [](std::uint8_t number) {
                                                      return CoopShowDelay::Us(number) / 1000;  // the puppet's lateness
                                                  }),
                                                  on_player));
}

std::vector<CoopNaviState::Body> PlayerBodies(CoopPuppet::Guest& guest) {
    const auto& director = CoopPuppet::TheDirector();
    std::vector<CoopNaviState::Body> bodies;
    for (std::uint8_t n = 1; n <= coop::protocol::kMaxPlayers; ++n) {
        std::vector<std::uint64_t> actors{director.LivePvpAimActor(n), director.LivePvpActor(n)};
        for (const std::uint64_t a : director.LivePvpParkedActors(n)) actors.push_back(a);
        for (const std::uint64_t a : actors) {
            CoopNaviState::Body b;
            b.player = n;
            if (a != 0 && guest.Read(a + CoopPvpNative::kActorId, &b.id, sizeof b.id)) bodies.push_back(b);
        }
    }
    return bodies;
}

std::optional<std::uint32_t> CursorLockId(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    namespace pn = CoopPvpNative;
    std::uint64_t cursor = 0;
    std::uint32_t id = pn::kNoLockId;
    if (main_base == 0 || !guest.Read(main_base + pn::kCursorManagerSlot, &cursor, sizeof cursor) || cursor == 0 ||
        !guest.Read(cursor + pn::kCursorLockLink + pn::kLinkActorId, &id, sizeof id)) {
        return std::nullopt;
    }
    return id;
}

namespace {
// NaviTargetNow with the target id kept (design-row481 P2-1: the 'navi own:' line also covers an enemy lock).
CoopNaviState::NaviLock NaviLockNow(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    namespace pn = CoopPvpNative;
    if (main_base == 0) return {};
    const auto bodies = PlayerBodies(guest);
    const auto read = [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); };
    const CoopNaviState::NaviLock t = CoopNaviState::NaviTarget(read, main_base, bodies);
    // The cursor link id only for the log line (NB2a: both ids side by side); it decides nothing here.
    std::uint32_t cursor_id = pn::kNoLockId;
    if (!bodies.empty()) {
        cursor_id = CursorLockId(guest, main_base).value_or(pn::kNoLockId);
    }
    static std::mutex mutex;  // the sender (present thread) and the override (calc thread) both call this
    static CoopNaviState::TargetLog log;
    std::lock_guard lock(mutex);
    if (const auto line = log.Line(t, bodies.size(), cursor_id)) LOG_INFO(Core, "{}", *line);
    return t;
}
}  // namespace

std::uint8_t NaviTargetNow(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    const CoopNaviState::NaviLock t = NaviLockNow(guest, main_base);
    const std::optional<std::int32_t> locking_on = OwnLockingOn();
    const bool zl = OwnZlHeld();
    // fix-form-player-lockon-0144: in a form with the ZL hold on, the hold player (CoopFormAnchor::HoldPlayer, published
    // by the forms caller) is held when her own pick names no player (or that one). As Link: none published, today's rule.
    const std::uint8_t hold = CoopFormAnchor::TheHoldShare().Get();
    const std::uint8_t player = CoopNaviState::HeldPlayerOrHold(t, locking_on, zl, hold);
    // fix-owner5b-u6: one line each time her own pick of a player's body is or stops being held back (no ZL lock).
    // One caller (coop_objects.cpp NaviOverrideFrame, calc thread).
    static std::uint8_t held_back = 0;
    const std::uint8_t now_held_back = player == 0 ? t.player : 0;
    if (now_held_back != held_back) {
        if (now_held_back != 0) {
            LOG_INFO(Core, "coop: navi target: P{}'s body is Navi's own pick with no ZL lock (LockingOn {}, ZL not "
                     "held): no Enemy override and no NAVI_STATE target, she stays by our Link (owner5b u6)",
                     now_held_back, locking_on ? std::to_string(*locking_on) : std::string("unread"));
        } else {
            const char* why = "she picked something else";
            if (player != 0 && CoopNaviState::HeldPlayer(t, locking_on, zl) == 0) {
                why = "held by the form's ZL hold";
            } else if (player != 0) {
                why = CoopNaviState::HeldSource(locking_on, zl) == CoopNaviState::HeldBy::locking_on ? "held by LockingOn 1"
                                                                                                    : "held by ZL held";
            }
            LOG_INFO(Core, "coop: navi target: P{}'s body no longer held back ({})", held_back, why);
        }
        held_back = now_held_back;
    }
    return player;
}

namespace {

// design-navi-target phase 1: our Npc_Navi's look state (her XLink property values, read where her AI's setter writes
// them: [[xlink+0x70]+0x98][index]) sent as NAVI_STATE. The indices are found by name, read only, once per Navi actor
// (again at most every Wings::kSearchMs while one is missing). No Navi, or one not read: no target (None).
// Phase 2: while our Navi's own target (design-form-attack B1: the Navi manager's target id, NaviTargetNow) is a body
// held by a ZL lock (fix-owner5b-u6: CoopNaviState::HeldPlayer) of another player (any of their live _Pvp bodies), `target` is that player and `rel` her place minus their body as
// SHOWN here (CoopPuppet::ShownBodyPlace), the body every other screen anchors her to.

void ShareNaviState(CoopPuppet::Guest& guest, NaviShare& s, coop::host::Session* session, std::uint64_t main_base,
                    const NaviSeen& seen, std::uint64_t now_ms) {
    if (NaviStateOff()) {
        s.own_type.store(0, std::memory_order_relaxed);
        return;
    }
    namespace na = CoopNaviState::addr;
    const std::uint64_t xlink = XLinkOf(guest, s.navi);
    if (s.navi != s.state_navi) {
        s.state_navi = s.navi;
        s.state_index = {};
        s.state_search_ms = 0;
    }
    const bool missing = std::any_of(s.state_index.begin(), s.state_index.end(), [](const auto& i) { return !i; });
    if (xlink != 0 && missing && (s.state_search_ms == 0 || now_ms - std::min(now_ms, s.state_search_ms) >= Wings::kSearchMs)) {
        s.state_search_ms = std::max<std::uint64_t>(now_ms, 1);
        const auto read = [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); };
        for (std::size_t i = 0; i < CoopNaviState::kProps; ++i) {
            if (!s.state_index[i]) s.state_index[i] = CoopNaviState::FindIndex(read, xlink, CoopNaviState::kPropNames[i]);
        }
        const bool still = std::any_of(s.state_index.begin(), s.state_index.end(), [](const auto& i) { return !i; });
        LOG_INFO(Core, "coop: navi state: our Npc_Navi {:#x}'s property indices {} {} {}{}", s.navi,
                 s.state_index[0].value_or(-1), s.state_index[1].value_or(-1), s.state_index[2].value_or(-1),
                 still ? " (" + CoopNaviState::TableHead(read, xlink) + ")" : std::string());
    }
    std::array<std::optional<std::int32_t>, CoopNaviState::kProps> values{};
    std::uint64_t user = 0, array = 0;
    if (xlink != 0 && guest.Read(xlink + na::kELinkUser, &user, sizeof user) && user != 0 &&
        guest.Read(user + na::kUserValues, &array, sizeof array) && array != 0) {
        for (std::size_t i = 0; i < CoopNaviState::kProps; ++i) {
            std::int32_t v = 0;
            if (s.state_index[i] && guest.Read(array + 4u * static_cast<std::uint64_t>(*s.state_index[i]), &v, sizeof v)) {
                values[i] = v;
            }
        }
    }
    CoopNaviState::State now = CoopNaviState::FromValues(values);
    const CoopNaviState::NaviLock lock = seen.present ? NaviLockNow(guest, main_base) : CoopNaviState::NaviLock{};
    // design-row481 P2-1: where our own Navi sits against the game's own hover point (the manager's target place)
    // and, on a player, against that body as shown here; once a second while she has a target.
    if (lock.navi_id != CoopNaviState::kNoLock) {
        std::optional<std::array<float, 3>> target_place;
        if (const std::uint64_t manager = CoopNaviOverride::ManagerAt(
                [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); }, main_base);
            manager != 0) {
            std::array<float, 3> v{};
            if (guest.Read(manager + CoopNaviState::addr::kManagerTargetPlace, v.data(), sizeof v)) target_place = v;
        }
        const auto body = lock.player != 0 ? BodyPlaceOf(lock.player) : std::nullopt;
        if (const auto line = s.own_log.Line(now_ms, lock, seen.position, target_place, body)) {
            LOG_INFO(Core, "{}", *line);
        }
    }
    // fix-owner5b-u6: a player only while ZL holds the lock (her LockingOn, read just above, or our ZL held: the one
    // rule of NaviTargetNow), never her own pick.
    // fix-form-player-lockon-0144: and the form's hold player, as NaviTargetNow.
    if (const std::uint8_t target = CoopNaviState::HeldPlayerOrHold(lock, values[CoopNaviState::kLockingOn],
                                                                    s.own_zl.load(std::memory_order_relaxed),
                                                                    CoopFormAnchor::TheHoldShare().Get());
        target != 0) {
        now = CoopNaviState::WithTarget(now, target, seen.position, BodyPlaceOf(target));
        if (now.target == 0 && s.logged_no_body != target) {
            s.logged_no_body = target;
            LOG_INFO(Core, "coop: navi state: our lock-on is on P{}, whose body has no shown place here (or she is over "
                     "{} m from it): sent with no target, the others place her by NAVI_SAMPLE",
                     target, coop::protocol::kMaxNaviOffset);
        }
    }
    if (now.target != 0) s.logged_no_body = 0;
    s.own_type.store(0x100u | now.type, std::memory_order_relaxed);
    const auto m = s.state_sender.Tick(now, now_ms);
    if (!m) {
        return;
    }
    const bool sent = session->with_client([&](coop::net::Client& c) { return c.send(*m); });
    if (!s.logged_state || !CoopNaviState::Sender::SameLook(*s.logged_state, now)) {  // (not her place alone)
        s.logged_state = now;
        LOG_INFO(Core, "coop: navi state: ours type {} lock {} hidden {} target {}, sending NAVI_STATE{}", now.type,
                 CoopNaviState::ValueOf(now, CoopNaviState::kLockingOn), CoopNaviState::ValueOf(now, CoopNaviState::kHidden),
                 now.target != 0 ? fmt::format("P{} ({:.2f} {:.2f} {:.2f} from their body)", now.target, now.rel[0],
                                               now.rel[1], now.rel[2])
                                 : std::string("none"),
                 sent ? "" : " (not sent)");
    }
}

// design-fix-493-2 phase 1 (review-0140-n C1): our own Navi's LockingOn property (the same index lookup and value
// read as ShareNaviState: [[xlink+0x70]+0x98][index]), solo, with Navi sharing off and with NAVI_STATE off too, so a
// form sees a live lock in every game (CoopFormAnchor::LiveLock). Read only; published for OwnLockingOn.
void ReadOwnLockingOn(CoopPuppet::Guest& guest, NaviShare& s, std::uint64_t now_ms) {
    namespace na = CoopNaviState::addr;
    if (s.navi != s.lock_navi) {
        s.lock_navi = s.navi;
        s.lock_index.reset();
        s.lock_search_ms = 0;
    }
    const std::uint64_t xlink = XLinkOf(guest, s.navi);
    if (xlink != 0 && !s.lock_index &&
        (s.lock_search_ms == 0 || now_ms - std::min(now_ms, s.lock_search_ms) >= Wings::kSearchMs)) {
        s.lock_search_ms = std::max<std::uint64_t>(now_ms, 1);
        const auto read = [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); };
        s.lock_index = CoopNaviState::FindIndex(read, xlink, CoopNaviState::kPropNames[CoopNaviState::kLockingOn]);
        if (s.lock_index) {
            LOG_INFO(Core, "coop: navi lock read (forms, any session): our Npc_Navi {:#x}'s LockingOn index {}", s.navi,
                     *s.lock_index);
        }
    }
    std::uint64_t user = 0, array = 0;
    std::int32_t v = 0;
    if (xlink != 0 && s.lock_index && guest.Read(xlink + na::kELinkUser, &user, sizeof user) && user != 0 &&
        guest.Read(user + na::kUserValues, &array, sizeof array) && array != 0 &&
        guest.Read(array + 4u * static_cast<std::uint64_t>(*s.lock_index), &v, sizeof v)) {
        s.own_locking_on.store(0x100u | (v != 0 ? 1u : 0u), std::memory_order_relaxed);
        return;
    }
    s.own_locking_on.store(0, std::memory_order_relaxed);
}

}  // namespace

void ShareNavi(Core::System& system, std::uint64_t main_base, coop::host::Session* session,
               const std::optional<Vec3>& link_position, const std::optional<CoopPuppet::Quat>& link_rotation) {
    static const bool off = Env("LICHII_COOP_NAVI_SHARE") == "0";
    NaviShare& s = TheShare();
    if (main_base == 0) {
        s.navi = 0;
        s.own_locking_on.store(0, std::memory_order_relaxed);
        s.own_zl.store(false, std::memory_order_relaxed);
    }
    if (off || session == nullptr || main_base == 0) {
        s.sender.Reset();
        s.state_sender.Reset();
        s.logged_state.reset();
        s.own_type.store(0, std::memory_order_relaxed);
    }
    if (main_base == 0) {
        return;
    }
    MemoryGuest guest(system.ApplicationMemory());
    const std::uint64_t now_ms = SteadyMs();
    // Our Npc_Navi found in every game (design-fix-493-2: the forms' LockingOn read needs her solo too); the sending
    // below still needs a session.
    if (s.navi != 0 && !ActorNamed(guest, s.navi, "Npc_Navi")) {
        s.navi = 0;  // a load made a new one (or none)
    }
    if (s.navi == 0 && (!s.searched || now_ms - std::min(now_ms, s.search_ms) >= Wings::kSearchMs)) {
        s.searched = true;
        s.search_ms = now_ms;
        s.navi = FindActor(guest, main_base, "Npc_Navi");
    }
    ReadOwnLockingOn(guest, s, now_ms);
    s.own_zl.store((CoopOcarinaSound::OwnPadButtons(system) & CoopNaviState::kPadZl) != 0, std::memory_order_relaxed);
    if (off || session == nullptr) {
        return;
    }
    NaviSeen seen;
    if (s.navi != 0) {
        namespace pa = CoopPuppet::addr;
        seen.present = ActorPresent(guest, s.navi) &&
                       guest.Read(s.navi + pa::kActorPosition, seen.position.data(), sizeof seen.position) &&
                       guest.Read(s.navi + pa::kActorRotation, seen.rotation.data(), sizeof seen.rotation);
    }
    ShareNaviState(guest, s, session, main_base, seen, now_ms);
    const auto m = s.sender.Tick(seen, link_position, link_rotation, now_ms, NearestOtherM());  // P3: by distance
    if (!m) {
        return;
    }
    const bool sent = session->with_client([&](coop::net::Client& c) { return c.send(*m); });
    const bool out = (m->flags & coop::protocol::kNaviShown) != 0;
    if (s.logged_out != out) {
        s.logged_out = out;
        LOG_INFO(Core, "coop: navi: our Npc_Navi {}, sending NAVI_SAMPLE{}",
                 out ? fmt::format("is out at {:.2f} {:.2f} {:.2f} from our Link", m->offset[0], m->offset[1],
                                   m->offset[2])
                     : std::string(s.navi != 0 ? "is not out" : "is not on the actor list"),
                 sent ? "" : " (not sent)");
    }
}

void OnEvent(const coop::net::Event& event) {
    if (event.kind == coop::net::EventKind::player_left) {
        TheShare().samples.Forget(event.player);
        TheShare().states.Forget(event.player);
        return;
    }
    if (event.kind != coop::net::EventKind::message) {
        return;
    }
    if (const auto* m = std::get_if<coop::protocol::NaviSample>(&event.message)) {
        TheShare().samples.Receive(*m, SteadyMs());
    }
    if (const auto* m = std::get_if<coop::protocol::NaviState>(&event.message)) {
        if (TheShare().states.Receive(*m, SteadyMs())) {
            LOG_INFO(Core, "coop: navi state: P{} type {} lock {} target {}", m->player_number, m->type,
                     (m->flags & coop::protocol::kNaviLockingOn) != 0 ? 1 : 0,
                     m->target != 0 ? "P" + std::to_string(m->target) : std::string("none"));
        }
    }
}

std::uint8_t NaviAttention(std::uint8_t number) {
    return TheShare().states.TypeOf(number, SteadyMs());
}

std::optional<std::uint8_t> OwnNaviAttention() {
    const std::uint32_t v = TheShare().own_type.load(std::memory_order_relaxed);
    if ((v & 0x100u) == 0) return std::nullopt;
    return static_cast<std::uint8_t>(v & 0xffu);
}

bool OwnZlHeld() {
    return TheShare().own_zl.load(std::memory_order_relaxed);
}

std::optional<std::int32_t> OwnLockingOn() {
    const std::uint32_t v = TheShare().own_locking_on.load(std::memory_order_relaxed);
    if ((v & 0x100u) == 0) return std::nullopt;
    return static_cast<std::int32_t>(v & 1u);
}

std::uint64_t FairyActor(std::uint8_t number) {
    Glue& glue = TheGlue();
    if (!glue.on) {
        return 0;
    }
    for (const auto& slot : glue.director->Slots()) {
        if (slot.number == number && slot.phase == CoopPuppet::Phase::live) {
            return slot.actor;
        }
    }
    return 0;
}

CoopRooms::Table RoomTable() {
    return LoadRooms();
}

} // namespace CoopFairy

#endif  // LICHII_COOP
