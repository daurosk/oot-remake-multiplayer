// SPDX-License-Identifier: GPL-3.0-or-later
//
// Another player's horse under their puppet (coop_ride.h, issue 199).

#include "coop_ride.h"

#include "coop/host/scene.hpp"
#include "coop_objects_sync.h"  // QuatOf, FrameAfter

#include <atomic>
#include <cmath>
#include <limits>

namespace CoopRide {

namespace proto = coop::protocol;

bool IsHorse(std::string_view actor_name) {
    return actor_name == kHorse;
}

namespace {

// a * b, rows.
Mat3 Mul(const Mat3& a, const Mat3& b) {
    Mat3 out{};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            float s = 0.0f;
            for (int k = 0; k < 3; ++k) {
                s += a[r * 3 + k] * b[k * 3 + c];
            }
            out[r * 3 + c] = s;
        }
    }
    return out;
}

Mat3 Transpose(const Mat3& m) {
    return {m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8]};
}

Vec3 Apply(const Mat3& m, const Vec3& v) {
    return {m[0] * v[0] + m[1] * v[1] + m[2] * v[2], m[3] * v[0] + m[4] * v[1] + m[5] * v[2],
            m[6] * v[0] + m[7] * v[1] + m[8] * v[2]};
}

bool Finite(const Vec3& v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

float Distance(const Vec3& a, const Vec3& b) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

constexpr Mat3 kIdentity{1, 0, 0, 0, 1, 0, 0, 0, 1};

} // namespace

Mat3 Relative(const Mat3& frame, const Mat3& what) {
    return Mul(Transpose(frame), what);
}
Mat3 Absolute(const Mat3& frame, const Mat3& relative) {
    return Mul(frame, relative);
}
Vec3 ToFrame(const Mat3& frame, const Vec3& world_offset) {
    return Apply(Transpose(frame), world_offset);
}
Vec3 FromFrame(const Mat3& frame, const Vec3& local_offset) {
    return Apply(frame, local_offset);
}

// ---------------------------------------------------------------- Rider

void Rider::Reset() {
    riding_ = false;
    off_left_ = 0;
    last_us_ = 0;
    tried_us_ = 0;
    horse_ = 0;
    free_ = false;
    seek_us_ = 0;
    sent_place_ = {};
}

bool Rider::Wants(bool riding, std::uint64_t now_us, bool own) const {
    if (!riding && own) {
        if (riding_) {
            return true;  // just got off: she is sent free at once, no gap for the others
        }
        // Followed (or her off sent) 30 times a second; looked for twice a second while she is not out.
        return seek_us_ == 0 || now_us >= seek_us_ + (free_ || off_left_ > 0 ? kEveryUs : kSeekEveryUs);
    }
    if (!riding && off_left_ == 0 && !riding_ && !free_) {
        return false;
    }
    return tried_us_ == 0 || now_us >= tried_us_ + kEveryUs || (!riding && (riding_ || free_));
}

std::optional<proto::PlayerRide> Rider::Tick(bool riding, const std::optional<Vec3>& position,
                                             const std::optional<Quat>& rotation,
                                             const std::vector<HorseSeen>& horses,
                                             std::uint64_t now_us, bool own) {
    if (riding) {
        tried_us_ = now_us;  // a walk was made for this Tick
    }
    if (riding && !(position && Finite(*position))) {
        return std::nullopt;  // our place unread this frame: not a dismount (no off, no new mount)
    }
    if (riding) {
        if (last_us_ != 0 && now_us < last_us_ + kEveryUs && riding_) {
            return std::nullopt;
        }
        const HorseSeen* best = nullptr;
        float best_d = kNear;
        for (const HorseSeen& h : horses) {
            const float d = Distance(h.position, *position);
            if (Finite(h.position) && d <= best_d) {
                best = &h;
                best_d = d;
            }
        }
        if (best == nullptr) {
            // Getting on (the horse not seen yet) or a horse we do not know:
            // nothing to draw under the puppet; it still shows riding.
            return std::nullopt;
        }
        const Mat3 frame = rotation ? CoopPuppet::QuatToMatrix(*rotation) : kIdentity;
        proto::PlayerRide m;
        m.flags = proto::kRideRiding;
        m.horse = std::string(kHorse);
        m.offset = ToFrame(frame, {best->position[0] - (*position)[0],
                                   best->position[1] - (*position)[1],
                                   best->position[2] - (*position)[2]});
        for (float& f : m.offset) {
            f = std::fmax(-proto::kMaxRideOffset, std::fmin(proto::kMaxRideOffset, f));
        }
        m.rotation = CoopObjects::QuatOf(Relative(frame, best->rotation));
        for (const float f : m.rotation) {
            if (!std::isfinite(f)) {
                return std::nullopt;
            }
        }
        if (best->animation && std::isfinite(best->animation->frame) &&
            std::isfinite(best->animation->rate) && !best->animation->name.empty() &&
            best->animation->name.size() <= proto::kMaxAnimationChars) {
            m.animation = best->animation;
        }
        riding_ = true;
        free_ = false;
        off_left_ = kOffSends;
        horse_ = best->address;
        last_us_ = now_us;
        return m;
    }
    if (own) {
        // On foot with Epona won: the Epona on our list is our own (the one we
        // just rode, else the nearest), sent where she is in the world.
        seek_us_ = now_us;
        const HorseSeen* best = nullptr;
        float best_d = std::numeric_limits<float>::infinity();
        const bool placed = position && Finite(*position);
        for (const HorseSeen& h : horses) {
            if (!Finite(h.position)) {
                continue;
            }
            if (h.address == horse_ && horse_ != 0) {
                best = &h;
                break;
            }
            const float d = placed ? Distance(h.position, *position) : 0.0f;
            if (best == nullptr || d < best_d) {
                best = &h;
                best_d = d;
            }
        }
        if (best != nullptr) {
            const bool moved = !free_ || Distance(best->position, sent_place_) > kStillM;
            if (free_ && !riding_ && now_us < last_us_ + (moved ? kEveryUs : kIdleEveryUs)) {
                return std::nullopt;
            }
            proto::PlayerRide m;
            m.flags = proto::kRideFree;
            m.horse = std::string(kHorse);
            m.place = best->position;
            for (const float f : m.place) {
                if (std::fabs(f) > proto::kMaxRidePlace) {
                    return std::nullopt;
                }
            }
            m.rotation = CoopObjects::QuatOf(best->rotation);
            for (const float f : m.rotation) {
                if (!std::isfinite(f)) {
                    return std::nullopt;
                }
            }
            if (best->animation && std::isfinite(best->animation->frame) &&
                std::isfinite(best->animation->rate) && !best->animation->name.empty() &&
                best->animation->name.size() <= proto::kMaxAnimationChars) {
                m.animation = best->animation;
            }
            riding_ = false;
            free_ = true;
            off_left_ = kOffSends;
            horse_ = best->address;
            last_us_ = now_us;
            sent_place_ = best->position;
            return m;
        }
        if ((free_ || riding_) && now_us < last_us_ + kGoneUs) {
            return std::nullopt;  // not seen on this walk: not gone yet
        }
    }
    if (riding_ || free_ || off_left_ > 0) {
        if (riding_ || free_) {
            riding_ = false;
            free_ = false;
            horse_ = 0;
        } else if (now_us < last_us_ + kEveryUs) {
            return std::nullopt;
        }
        if (off_left_ == 0) {
            return std::nullopt;
        }
        --off_left_;
        last_us_ = now_us;
        proto::PlayerRide off;
        return off;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------- Rides

void Rides::Receive(const proto::PlayerRide& ride, std::uint64_t now_us) {
    if (ride.player_number < 1 || ride.player_number > proto::kMaxPlayers) {
        return;
    }
    std::lock_guard lock(mutex_);
    Ride& r = rides_[ride.player_number];
    // Ridden or free, it is the same horse: one copy from the first message
    // until she is gone (off, or not heard of), whoever gets on or off.
    const bool was = r.message.flags != 0 && r.at_us != 0 && now_us < r.at_us + kStaleUs;
    const bool is = ride.flags != 0;
    if (is && (!was || r.message.horse != ride.horse)) {
        ++r.mount;
    }
    r.message = ride;
    r.at_us = now_us;
}

void Rides::Forget(std::uint8_t number) {
    std::lock_guard lock(mutex_);
    rides_.erase(number);
}

std::uint8_t Rides::FlagsOf(std::uint8_t number, std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    const auto it = rides_.find(number);
    if (it == rides_.end() || it->second.at_us == 0 || now_us >= it->second.at_us + kStaleUs) {
        return 0;
    }
    return it->second.message.flags;
}

std::vector<CoopPose::CopyTarget> PoseTargets(const std::map<std::uint64_t, std::uint64_t>& live) {
    // Ride keys: kKeyBit | number << 32 | mount (Plan); the other copy kinds have other bits of 58-63 set.
    constexpr unsigned kKindShift = 58;
    std::vector<CoopPose::CopyTarget> out;
    for (const auto& [key, actor] : live) {
        if ((key >> kKindShift) != (Rides::kKeyBit >> kKindShift) || actor == 0) {
            continue;
        }
        const auto number = static_cast<std::uint8_t>((key >> 32) & 0xff);
        if (number < 1 || number > proto::kMaxPlayers) {
            continue;
        }
        out.push_back(CoopPose::CopyTarget{number, actor, key & 0xffffffffull});
    }
    return out;
}

std::vector<CoopSpawn::Copy> Rides::Plan(const std::optional<std::string>& scene, bool local_event,
                                         const std::vector<CoopPuppet::Remote>& remotes,
                                         std::uint32_t live_puppets, std::uint64_t now_us) {
    std::vector<CoopSpawn::Copy> out;
    std::map<std::uint8_t, Ride> rides;
    {
        std::lock_guard lock(mutex_);
        rides = rides_;
    }
    std::map<std::uint8_t, std::uint8_t> shown;
    for (const auto& r : remotes) {
        if (r.number < 1 || r.number > proto::kMaxPlayers) {
            continue;
        }
        const auto it = rides.find(r.number);
        if (it == rides.end()) {
            continue;
        }
        const Ride& ride = it->second;
        const bool unridden = (ride.message.flags & proto::kRideFree) != 0;
        const bool fresh = ride.at_us != 0 && now_us < ride.at_us + kStaleUs && ride.message.flags != 0;
        if (!fresh || (live_puppets & (1u << r.number)) == 0 || !(r.fade > 0.0f) || !scene) {
            continue;
        }
        const std::optional<std::string_view> theirs =
            coop::host::view_of(r.scene);
        const std::optional<std::string_view> anim =
            coop::host::name_of(r.anim);
        // The rider's own game says when it rides (its fresh PLAYER_RIDE). The
        // puppet's command is a sample that can trail it or miss a frame, and
        // waiting for it to name a horse left the rider seated on nothing.
        // Here only: are they in our place, and is no cutscene of ours on.
        if (coop::host::visibility(std::string_view(*scene), local_event, theirs, r.status, anim) ==
                coop::host::Visibility::hide ||
            !r.adult) {
            continue;  // elsewhere, our cutscene, or a child (only an adult rides Epona)
        }
        const Mat3 frame = r.rotation ? CoopPuppet::QuatToMatrix(*r.rotation) : kIdentity;
        CoopSpawn::Copy c;
        c.key = kKeyBit | (std::uint64_t(r.number) << 32) | ride.mount;
        c.actor = ride.message.horse;
        if (unridden) {
            // Nobody on her: where her owner's game has her, not by the puppet.
            c.position = ride.message.place;
            c.rotation = CoopPuppet::QuatToMatrix(ride.message.rotation);
        } else {
            const Vec3 d = FromFrame(frame, ride.message.offset);
            c.position = {r.position[0] + d[0], r.position[1] + d[1], r.position[2] + d[2]};
            c.rotation = Absolute(frame, CoopPuppet::QuatToMatrix(ride.message.rotation));
        }
        if (ride.message.animation) {
            proto::Animation a = *ride.message.animation;
            a.frame = CoopObjects::FrameAfter(a.frame, a.rate,
                                              std::int64_t(now_us) - std::int64_t(ride.at_us));
            c.animation = std::move(a);
        }
        out.push_back(std::move(c));
        shown[r.number] = unridden ? proto::kRideFree : proto::kRideRiding;
    }
    for (const auto& [number, how] : shown) {
        const auto had = shown_.find(number);
        const std::uint8_t before = had != shown_.end() ? had->second : std::uint8_t{0};
        if (before == how) {
            continue;
        }
        if (how == proto::kRideRiding) {
            changes_.push_back("P" + std::to_string(number) + " rides " +
                               rides[number].message.horse + " (horse copy " +
                               std::string(kHorseStandIn) + (before != 0 ? ", the same copy)" : ")"));
        } else {
            changes_.push_back("P" + std::to_string(number) + "'s " + rides[number].message.horse +
                               (before != 0 ? std::string(" waits, nobody on her (the same copy)")
                                            : " is here, nobody on her (horse copy " +
                                                  std::string(kHorseStandIn) + ")"));
        }
    }
    for (const auto& [number, how] : shown_) {
        if (how != 0 && shown.count(number) == 0) {
            changes_.push_back("P" + std::to_string(number) +
                               (how == proto::kRideRiding ? " off the horse (copy deleted)"
                                                          : "'s horse gone (copy deleted)"));
        }
    }
    shown_ = std::move(shown);
    return out;
}

std::vector<std::string> Rides::Changes() {
    std::vector<std::string> out;
    out.swap(changes_);
    return out;
}

} // namespace CoopRide

#ifdef LICHII_COOP

#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <unordered_map>

#include <fmt/format.h>

#include "common/logging.h"
#include "core/core.h"
#include "core/memory.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_horse_hit.h"

namespace CoopRide {
namespace {

using u64 = std::uint64_t;
using u32 = std::uint32_t;
using s32 = std::int32_t;

// The live actor list, as coop_spawn.cpp walks it (docs/objects.md).
constexpr u64 kManagerLists = 0x118;
constexpr u64 kListHead = 0x670;
constexpr u64 kListCount = 0x10;
constexpr u64 kNodeOwner = 0x10;
constexpr u64 kActorNode = 0x538;
constexpr u64 kActorName = 0x260;
constexpr u64 kAsSlotRate = 0xd4;
constexpr std::size_t kMaxWalk = 8192;
constexpr float kLookM = 6.0f;  // the log's "what is around us" when no horse is found

bool Off() {
    const char* v = std::getenv("LICHII_COOP_RIDE");
    return v != nullptr && std::string_view(v) == "0";
}

template <typename T>
std::optional<T> Get(Core::Memory::Memory& memory, u64 address) {
    if (address < 0x1000 || !memory.IsValidVirtualAddressRange(address, sizeof(T))) {
        return std::nullopt;
    }
    T value{};
    memory.ReadBlockUnsafe(address, &value, sizeof(T));
    return value;
}

std::string Name(Core::Memory::Memory& memory, u64 actor) {
    const auto p = Get<u64>(memory, actor + kActorName);
    std::array<char, 64> buf{};
    if (!p || !memory.IsValidVirtualAddressRange(*p, buf.size())) {
        return "?";
    }
    memory.ReadBlockUnsafe(*p, buf.data(), buf.size() - 1);
    return std::string(buf.data(), strnlen(buf.data(), buf.size()));
}

// The horse's AS slot 0, as coop_spawn reads a bomb's (docs/puppet.md "Animation").
std::optional<proto::Animation> Slot0(Core::Memory::Memory& memory, u64 actor) {
    namespace addr = CoopPuppet::addr;
    u64 at = actor;
    for (const u64 step : addr::kControllerPath) {
        const auto next = Get<u64>(memory, at + step);
        if (!next || *next == 0) {
            return std::nullopt;
        }
        at = *next;
    }
    const auto count = Get<s32>(memory, at + addr::kSlotCount);
    const auto array = Get<u64>(memory, at + addr::kSlots);
    const auto slot = array && *array != 0 ? Get<u64>(memory, *array) : std::nullopt;
    if (!count || *count < 1 || !slot || *slot == 0) {
        return std::nullopt;
    }
    const auto text = Get<u64>(memory, *slot + addr::kSlotName);
    const auto frame = Get<float>(memory, *slot + addr::kSlotFrame);
    const auto rate = Get<float>(memory, *slot + kAsSlotRate);
    std::array<char, 64> buf{};
    if (!text || *text == 0 || !frame || !rate || !std::isfinite(*frame) || !std::isfinite(*rate) ||
        !memory.IsValidVirtualAddressRange(*text, buf.size())) {
        return std::nullopt;
    }
    memory.ReadBlockUnsafe(*text, buf.data(), buf.size() - 1);
    proto::Animation a;
    a.name = std::string(buf.data(), strnlen(buf.data(), buf.size()));
    if (a.name.empty() || a.name.size() > proto::kMaxAnimationChars) {
        return std::nullopt;
    }
    a.frame = *frame;
    a.rate = *rate;
    return a;
}

// WeRide: -1 not known, 0 on foot, 1 riding (set by Glue::Frame in a session, read by any thread).
std::atomic<int> g_we_ride{-1};

class Glue {
public:
    void Frame(Core::System& system, u64 main_base, coop::host::Session* session,
               const std::optional<std::string>& scene, bool local_event,
               const std::optional<Vec3>& own_position, const std::optional<Quat>& own_rotation,
               const std::optional<proto::Animation>& own_animation, u64 now_us, u64 server_now_us,
               const std::function<bool()>& owns_epona) {
        if (session == nullptr || main_base == 0 || now_us == 0 || server_now_us == 0) {
            if (drawing_) {
                CoopSpawn::TheDirector().SetRides(0, {});
                drawing_ = false;
            }
            rider_.Reset();
            SetSource(0);
            g_we_ride.store(-1, std::memory_order_relaxed);
            return;
        }
        main_ = main_base;
        // Ours: send while we ride.
        const bool riding =
            own_animation &&
            coop::host::activity_of(std::string_view(own_animation->name)) == coop::host::Activity::riding;
        // (the play-test state's WeRide: the same read, no second one per frame)
        g_we_ride.store(own_animation ? (riding ? 1 : 0) : -1, std::memory_order_relaxed);
        // Whether this game has won Epona (OwnedHorseList.ActorName holds Animal_Epona_Adult, row 294), asked once a second
        if (owns_epona && (owns_at_us_ == 0 || now_us >= owns_at_us_ + 1'000'000)) {
            const bool owns = owns_epona();
            if (owns != owns_ || owns_at_us_ == 0) {
                LOG_INFO(Core, "coop: ride: {}",
                         owns ? "Epona is ours (Get_Epona Complete): she is sent while nobody rides her too"
                              : "Epona not won in this game: a horse is sent only while we ride");
            }
            owns_ = owns;
            owns_at_us_ = now_us;
        }
        if (rider_.Wants(riding, now_us, owns_)) {
            std::vector<HorseSeen> horses;
            if (riding || owns_) {
                Walk(system.ApplicationMemory(), horses);
            }
            const bool was = rider_.Riding();
            const bool was_free = rider_.Free();
            if (auto m = rider_.Tick(riding, own_position, own_rotation, horses, now_us, owns_)) {
                const bool sent = session->with_client([&](coop::net::Client& c) { return c.send(*m); });
                if (rider_.Free() != was_free) {
                    LOG_INFO(Core, "coop: ride: our Epona {}{}",
                             rider_.Free() ? fmt::format("is out with nobody on her at {:.1f} {:.1f} {:.1f}, "
                                                         "sending PLAYER_RIDE free",
                                                         m->place[0], m->place[1], m->place[2])
                                           : rider_.Riding() ? std::string("has us on her again")
                                                             : std::string("is gone, off sent"),
                             sent ? "" : " (not sent)");
                }
                if (rider_.Riding() != was || (!was && !rider_.Riding() && !logged_off_)) {
                    if (rider_.Riding()) {
                        mounted_us_ = now_us;
                    }
                    LOG_INFO(Core, "coop: ride: we {} ({} horse{} seen, '{}'{}){}",
                             rider_.Riding() ? "ride Animal_Epona_Adult, sending PLAYER_RIDE"
                                             : "got off, riding off sent",
                             horses.size(), horses.size() == 1 ? "" : "s",
                             own_animation ? own_animation->name : std::string("no command"),
                             rider_.Riding() ? std::string()
                                             : fmt::format(", after {:.1f} s",
                                                           double(now_us - mounted_us_) / 1e6),
                             sent ? "" : " (not sent)");
                    logged_off_ = !rider_.Riding();
                }
            } else if (riding && !rider_.Riding() && !logged_none_ && own_position) {
                std::string near;
                std::vector<HorseSeen> again;
                Walk(system.ApplicationMemory(), again, own_position, &near);
                LOG_INFO(Core,
                         "coop: ride: we ride ('{}') but no {} within {:.0f} m on the list ({} seen); "
                         "within {:.0f} m: {}",
                         own_animation->name, kHorse, Rider::kNear, horses.size(), kLookM,
                         near.empty() ? "nothing" : near);
                logged_none_ = true;
            }
            if (rider_.Riding()) {
                logged_none_ = false;
            }
        }
        // anim-sync-all P1: the horse we send PLAYER_RIDE for is a pose source too (every bone: her gears, head,
        // tail, saddle), so the others' copy of her moves as she does here.
        SetSource((rider_.Riding() || rider_.Free()) ? rider_.Horse() : 0);
        // anim-sync-all P3 (coop_horse_hit.h): our hits on their horses go out; theirs on ours are replayed on her.
        CoopHorseHitGame::Frame(session, (rider_.Riding() || rider_.Free()) ? rider_.Horse() : 0,
                                [this, now_us](std::uint8_t n) { return rides_.FlagsOf(n, now_us); });
        // Theirs: a horse under each riding puppet.
        if (!CoopPuppet::LivePuppets() && !drawing_) {
            return;
        }
        CoopSpawn::UseDirector();
        auto copies = rides_.Plan(scene, local_event, CoopPuppet::Collect(session, server_now_us),
                                  CoopPuppet::LivePuppets(), now_us);
        for (const auto& line : rides_.Changes()) {
            LOG_INFO(Core, "coop: ride: {}", line);
        }
        drawing_ = !copies.empty();
        CoopSpawn::TheDirector().SetRides(main_base, std::move(copies));
    }

    void Receive(const coop::net::Event& event, u64 now_us) {
        if (event.kind == coop::net::EventKind::player_left) {
            rides_.Forget(event.player);
            return;
        }
        if (event.kind != coop::net::EventKind::message) {
            return;
        }
        if (const auto* r = std::get_if<proto::PlayerRide>(&event.message)) {
            rides_.Receive(*r, now_us);
        } else if (const auto* h = std::get_if<proto::HorseHit>(&event.message)) {
            CoopHorseHitGame::Receive(*h);  // anim-sync-all P3
        }
    }

private:
    // The horses on our actor list (name cached by address).
    // `near` set: also the names of the actors within kLookM of `own`, for
    // the log line of a ride with no horse found.
    void Walk(Core::Memory::Memory& memory, std::vector<HorseSeen>& out,
              const std::optional<Vec3>& own = std::nullopt, std::string* near = nullptr) {
        const auto manager = Get<u64>(memory, main_ + CoopPuppet::addr::kActorManagerPtr);
        const auto lists =
            manager && *manager != 0 ? Get<u64>(memory, *manager + kManagerLists) : std::nullopt;
        if (!lists || *lists == 0) {
            return;
        }
        const u64 head = *lists + kListHead;
        std::unordered_map<u64, std::string> names;
        std::size_t walked = 0;
        auto node = Get<u64>(memory, head);
        while (node && *node != 0 && *node != head && walked < kMaxWalk) {
            ++walked;
            const auto owner = Get<u64>(memory, *node + kNodeOwner);
            if (owner && *owner + kActorNode == *node) {
                const u64 a = *owner;
                auto it = names_.find(a);
                std::string name = it != names_.end() ? it->second : Name(memory, a);
                if (near != nullptr && own && near->size() < 400) {
                    Vec3 at{};
                    for (std::size_t i = 0; i < 3; ++i) {
                        at[i] = Get<float>(memory, a + CoopPuppet::addr::kActorPosition + 4 * i)
                                    .value_or(std::numeric_limits<float>::infinity());
                    }
                    if (const float d = Distance(at, *own); d <= kLookM) {
                        *near += fmt::format("{}{} {:.1f} m", near->empty() ? "" : ", ", name, d);
                    }
                }
                if (IsHorse(name)) {
                    HorseSeen h;
                    h.address = a;
                    for (std::size_t i = 0; i < 3; ++i) {
                        h.position[i] =
                            Get<float>(memory, a + CoopPuppet::addr::kActorPosition + 4 * i).value_or(0.0f);
                    }
                    if (const u64 r = a + CoopPuppet::addr::kActorRotation;
                        memory.IsValidVirtualAddressRange(r, sizeof(Mat3))) {
                        memory.ReadBlockUnsafe(r, h.rotation.data(), sizeof(Mat3));
                    }
                    h.animation = Slot0(memory, a);
                    out.push_back(std::move(h));
                }
                names.emplace(a, std::move(name));
            }
            node = Get<u64>(memory, *node);
        }
        names_ = std::move(names);
    }

    // anim-sync-all P1: our horse as CoopPose's horse source (0 none), set when it changes.
    void SetSource(u64 horse) {
        if (horse == source_) {
            return;
        }
        source_ = horse;
        CoopPose::SetSources(CoopPose::SourceKind::horse,
                             horse != 0 ? std::vector<std::uint64_t>{horse} : std::vector<std::uint64_t>{});
        LOG_INFO(Core, "coop: ride: our Epona's pose {}",
                 horse != 0 ? fmt::format("is sent with ours (actor {:#x})", horse)
                            : std::string("is no longer sent"));
    }

    u64 main_ = 0;
    u64 source_ = 0;
    Rider rider_;
    Rides rides_;
    bool drawing_ = false;
    bool logged_none_ = false;
    bool logged_off_ = true;
    u64 mounted_us_ = 0;  // for the log: how long the ride was
    bool owns_ = false;   // Epona in our OwnedHorseList, as last asked
    u64 owns_at_us_ = 0;
    std::unordered_map<u64, std::string> names_;
};

Glue& TheGlue() {
    static Glue glue;
    return glue;
}

std::uint64_t SteadyUs() {
    return std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count());
}

} // namespace

void Frame(Core::System& system, std::uint64_t main_base, coop::host::Session* session,
           const std::optional<std::string>& scene, bool local_event,
           const std::optional<Vec3>& own_position, const std::optional<Quat>& own_rotation,
           const std::optional<proto::Animation>& own_animation, std::uint64_t server_now_us,
           const std::function<bool()>& owns_epona) {
    static const bool off = Off();
    if (off) {
        return;
    }
    // Steady time on both sides: Receive stamps with it too (the network thread).
    TheGlue().Frame(system, main_base, session, scene, local_event, own_position, own_rotation,
                    own_animation, SteadyUs(), server_now_us, owns_epona);
}

void OnEvent(const coop::net::Event& event) {
    static const bool off = Off();
    if (!off) {
        TheGlue().Receive(event, SteadyUs());
    }
}

std::optional<bool> WeRide() {
    const int v = g_we_ride.load(std::memory_order_relaxed);
    return v < 0 ? std::nullopt : std::optional<bool>(v == 1);
}

} // namespace CoopRide

#endif  // LICHII_COOP
