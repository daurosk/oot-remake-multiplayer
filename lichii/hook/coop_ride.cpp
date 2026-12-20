// SPDX-License-Identifier: GPL-3.0-or-later
//
// Another player's horse under their puppet (coop_ride.h, issue 199).

#include "coop_ride.h"

#include "coop/host/scene.hpp"
#include "coop_objects_sync.h"  // QuatOf, FrameAfter

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <utility>

namespace CoopRide {

namespace proto = coop::protocol;

bool IsHorse(std::string_view actor_name) {
    return actor_name == kHorse;
}

bool HorseSeatOn() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_HORSE_SEAT");
        return v != nullptr && *v != '\0' && std::string_view(v) != "0";
    }();
    return on;
}

std::vector<std::uint64_t> CopyHorses(const std::map<std::uint64_t, std::uint64_t>& live) {
    std::vector<std::uint64_t> out;
    for (const auto& t : PoseTargets(live)) {  // ride keys of players 1..kMaxPlayers, made
        out.push_back(t.actor);
    }
    return out;
}

void DropCopies(std::vector<HorseSeen>& horses, const std::vector<std::uint64_t>& copies) {
    std::erase_if(horses, [&](const HorseSeen& h) {
        return std::find(copies.begin(), copies.end(), h.address) != copies.end();
    });
}

namespace {
std::mutex g_copies_mutex;
std::vector<std::uint64_t> g_copy_horses;  // guarded
std::vector<RefusedHorse> g_refused;       // guarded
} // namespace

void SetCopyHorseActors(std::vector<std::uint64_t> actors) {
    std::lock_guard lock(g_copies_mutex);
    g_copy_horses = std::move(actors);
}

std::vector<std::uint64_t> CopyHorseActors() {
    std::lock_guard lock(g_copies_mutex);
    return g_copy_horses;
}

bool IsCopyHorse(std::uint64_t actor) {
    std::lock_guard lock(g_copies_mutex);
    return actor != 0 && std::find(g_copy_horses.begin(), g_copy_horses.end(), actor) != g_copy_horses.end();
}

void RefuseCopyHorse(std::uint64_t actor, bool unlockable) {
    std::lock_guard lock(g_copies_mutex);
    if (actor != 0 && g_refused.size() < 16 &&
        std::none_of(g_refused.begin(), g_refused.end(), [actor](const RefusedHorse& r) { return r.actor == actor; })) {
        g_refused.push_back(RefusedHorse{actor, unlockable});
    }
}

std::vector<RefusedHorse> TakeRefusedCopyHorses() {
    std::lock_guard lock(g_copies_mutex);
    return std::exchange(g_refused, {});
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

// ---------------------------------------------------------------- NoRidePrompt

NoRidePrompt::Step NoRidePrompt::Frame(const std::vector<Copy>& copies) {
    Step out;
    const auto live = [&copies](std::uint64_t actor) {
        return std::any_of(copies.begin(), copies.end(), [actor](const Copy& c) { return c.actor == actor; });
    };
    for (auto it = tries_.begin(); it != tries_.end();) {
        it = live(it->first) ? std::next(it) : tries_.erase(it);
    }
    for (auto it = done_.begin(); it != done_.end();) {
        it = live(it->first) ? std::next(it) : done_.erase(it);
    }
    for (const Copy& c : copies) {
        if (c.actor == 0 || c.sender == 0) {
            continue;
        }
        const auto said = done_.find(c.actor);
        if (said != done_.end() && !said->second) {
            continue;  // given up (refused: deleted by the next ride Frame)
        }
        char line[200];
        if (((c.reasons >> kReason) & 1u) != 0) {
            tries_.erase(c.actor);
            if (said == done_.end()) {
                done_[c.actor] = true;
                std::snprintf(line, sizeof line,
                              "P%u's horse copy %#llx: no ride prompt (the game's attention switch)",
                              unsigned(c.number), static_cast<unsigned long long>(c.actor));
                out.lines.push_back(line);
            }
            continue;
        }
        // Our bit clear (never set, or the copy was re-made at this address): switch it off.
        if (said != done_.end()) {
            done_.erase(said);
        }
        const auto t = tries_.find(c.actor);
        if (t != tries_.end() && t->second >= kTries) {
            done_[c.actor] = false;
            tries_.erase(t);
            std::snprintf(line, sizeof line,
                          "P%u's horse copy %#llx: her ride prompt would not switch off after %u calls: given up",
                          unsigned(c.number), static_cast<unsigned long long>(c.actor), kTries);
            out.warnings.push_back(line);
            out.refuse.push_back(c.actor);
            continue;
        }
        if (!out.call) {
            out.call = c;
        }
    }
    return out;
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
    // fix-epona-ride-sync-0144: what we hear of each player's horse, for the log (Heard): their first ride, and each
    // change of riding / free / off (or a ride after a silence over kStaleUs).
    const bool heard = r.at_us != 0 && now_us < r.at_us + kStaleUs;
    if ((!heard || r.message.flags != ride.flags) && heard_.size() < 64) {
        const std::string who = "heard P" + std::to_string(ride.player_number) + ": ";
        heard_.push_back(who + ((ride.flags & proto::kRideRiding) != 0 ? "riding " + ride.horse
                                : (ride.flags & proto::kRideFree) != 0 ? ride.horse + " out, nobody on her"
                                                                        : std::string("off the horse")));
    }
    // build-sync-epona-0144 P1: a free horse's speed, from her last free place heard (a stand still, a ride between, a
    // silence or a jump past kMaxSpeed: none).
    Vec3 velocity{};
    if ((ride.flags & proto::kRideFree) != 0 && was && (r.message.flags & proto::kRideFree) != 0 &&
        r.message.horse == ride.horse && now_us > r.at_us + 10'000 && Finite(ride.place) && Finite(r.message.place)) {
        const float dt = float(now_us - r.at_us) / 1e6f;
        const Vec3 v{(ride.place[0] - r.message.place[0]) / dt, (ride.place[1] - r.message.place[1]) / dt,
                     (ride.place[2] - r.message.place[2]) / dt};
        if (Finite(v) && std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) <= kMaxSpeed) {
            velocity = v;
        }
    }
    r.velocity = velocity;
    // A rider's seat (their horse in their Link's frame) is every rider's: the seat a ride with none sent uses.
    if ((ride.flags & proto::kRideRiding) != 0 && Finite(ride.offset)) {
        seat_ = ride.offset;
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
    // Ride keys: kKeyBit | number << 32 | serial (Plan: the newest copy is the highest); the other copy kinds have other bits of 58-63 set.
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
    Vec3 seat{};
    {
        std::lock_guard lock(mutex_);
        rides = rides_;
        seat = seat_;
    }
    std::map<std::uint8_t, std::uint8_t> shown;
    for (const auto& r : remotes) {
        if (r.number < 1 || r.number > proto::kMaxPlayers) {
            continue;
        }
        const auto it = rides.find(r.number);
        const Ride* ride = it != rides.end() ? &it->second : nullptr;
        const std::optional<std::string_view> theirs =
            coop::host::view_of(r.scene);
        const std::optional<std::string_view> anim =
            coop::host::name_of(r.anim);
        // Heard: a PLAYER_RIDE of theirs under kStaleUs old (riding, free or off).
        const bool heard = ride != nullptr && ride->at_us != 0 && now_us < ride->at_us + kStaleUs;
        const bool fresh = heard && ride->message.flags != 0;
        const bool unridden = fresh && (ride->message.flags & proto::kRideFree) != 0;
        // fix-epona-ride-sync-0144 (owner 12-14: a rider floated in the air on the others' screens, no horse under
        // them; owner log: P1's puppet showed 'riding' for its whole ride, HorseWait to DismountHorse, and no
        // "P1 rides" line ever came: no fresh PLAYER_RIDE of theirs here). Their command names a horse and their
        // game has sent no ride at all (never, or none for kStaleUs): the horse copy goes under them anyway, at the
        // seat (Rides::Seat), turned with them. A ride their game does send replaces it with the same key (Receive's
        // next mount), so the horse never blinks; their game's "off" (a fresh ride with no flags) is believed.
        const bool seat_only = !heard && coop::host::activity_of(anim) == coop::host::Activity::riding;
        // build-sync-epona-0144 P2: their game says riding, their own command has been on foot for kGetOffUs: they
        // got off and the off is late or lost. The copy gets off too: it stays standing where it was last drawn.
        bool got_off = false;
        if (fresh && !unridden && anim && coop::host::activity_of(anim) != coop::host::Activity::riding) {
            const auto since = afoot_since_.try_emplace(r.number, now_us).first->second;
            got_off = now_us >= since + kGetOffUs && drawn_.count(r.number) != 0;
        } else {
            afoot_since_.erase(r.number);
        }
        if ((!fresh && !seat_only) || !(r.fade > 0.0f) || !scene) {
            continue;
        }
        // A ridden horse goes under their puppet, so it needs that puppet drawn here. A free one stands where her
        // owner's game has her (fix-epona-ride-sync-0144: not only while their puppet is live here, so a player's
        // own Epona is seen whatever body stands for them).
        if (!unridden && !got_off && (live_puppets & (1u << r.number)) == 0) {
            continue;
        }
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
        // (seat only: the mount Receive gives their next ride, so that ride keeps this copy)
        const std::uint32_t mount = seat_only ? (ride != nullptr ? ride->mount : 0u) + 1u : ride->mount;
        if (const auto no = refused_.find(r.number); no != refused_.end() && no->second == mount) {
            continue;  // design-epona-native-seat-0144 read guard: this mount's copy was linked by the horse manager
        }
        // design-epona-p4-fail-0144 P1 (fault 2): the key's low bits are a serial per player, not the mount. The
        // Director makes one actor per key and never twice, and the mount goes up only when the RIDER's side starts
        // again: a watcher who left and came back (or had a cutscene) got the spent key and no horse. A new serial
        // when they were not shown last frame or the mount changed; else the same (riding <-> free, a seat: no blink).
        // design-epona-p4-fail-0144 P3 (c): the game's own horse only for a player shown by their real Player (it has a
        // Rider); the stand-in for one shown by a pack puppet. A bound seat keeps the copy it is on.
        const auto last = drawn_.find(r.number);
        const bool seated = r.number < 32 && (seated_ & (1u << r.number)) != 0 && last != drawn_.end();
        const bool real = native_ && (seated ? last->second.real : r.number < 32 && (seat_players_ & (1u << r.number)) != 0);
        Serial& s = serials_[r.number];
        if (s.serial == 0 || shown_.count(r.number) == 0 || s.mount != mount || s.real != real) {
            ++s.serial;
            s.mount = mount;
            s.real = real;
        }
        c.key = kKeyBit | (std::uint64_t(r.number) << 32) | s.serial;
        c.actor = seat_only ? std::string(kHorse) : ride->message.horse;
        // design-epona-native-seat-0144 P1: the game's own horse (her brain held by the Director's hold entry,
        // CopyHorseActors), placed with her setter so her physics takes the place written.
        c.real = real;
        c.setter = real;
        if (native_ && !real) stand_in_keys_.insert(c.key);
        if (got_off) {
            c.position = last->second.position;
            c.rotation = last->second.rotation;
        } else if (unridden) {
            // Nobody on her: where her owner's game has her, not by the puppet (build-sync-epona-0144 P1: glided there
            // from where the copy was last drawn; put back when it drifted past kPutBackM).
            const std::int64_t ahead =
                std::clamp<std::int64_t>(std::int64_t(now_us) - std::int64_t(ride->at_us), 0, std::int64_t(kAheadMaxUs));
            Vec3 want = ride->message.place;
            for (std::size_t i = 0; i < 3; ++i) {
                want[i] += ride->velocity[i] * float(ahead) / 1e6f;
            }
            Vec3 at = want;
            if (last != drawn_.end() && now_us > last->second.at_us) {
                const float off = Distance(last->second.position, want);
                if (off > kPutBackM) {
                    char line[160];
                    std::snprintf(line, sizeof line, "P%u's %s copy put back on her owner's place (%.1f m off)",
                                  unsigned(r.number), ride->message.horse.c_str(), off);
                    changes_.push_back(line);
                } else {
                    const float dt = float(now_us - last->second.at_us);
                    const float k = 1.0f - std::exp(-dt / kGlideTauUs);
                    for (std::size_t i = 0; i < 3; ++i) {
                        const float moved = last->second.position[i] + ride->velocity[i] * dt / 1e6f;
                        at[i] = moved + (want[i] - moved) * k;
                    }
                }
            } else if (last != drawn_.end()) {
                at = last->second.position;  // drawn already this frame time
            }
            c.position = at;
            c.rotation = CoopPuppet::QuatToMatrix(ride->message.rotation);
        } else {
            const Vec3 d = FromFrame(frame, seat_only ? seat : ride->message.offset);
            c.position = {r.position[0] + d[0], r.position[1] + d[1], r.position[2] + d[2]};
            c.rotation = seat_only ? frame : Absolute(frame, CoopPuppet::QuatToMatrix(ride->message.rotation));
        }
        if (!seat_only && ride->message.animation) {
            proto::Animation a = *ride->message.animation;
            a.frame = CoopObjects::FrameAfter(a.frame, a.rate,
                                              std::int64_t(now_us) - std::int64_t(ride->at_us));
            c.animation = std::move(a);
        }
        drawn_[r.number] = Drawn{c.position, c.rotation.value_or(Mat3{1, 0, 0, 0, 1, 0, 0, 0, 1}), now_us, c.key, c.actor, c.real};
        out.push_back(std::move(c));
        shown[r.number] = got_off ? kShownOff : unridden ? proto::kRideFree : seat_only ? kShownSeat : proto::kRideRiding;
    }
    // design-epona-native-seat-0144 P3: a horse copy whose rider's Link copy is still seated on it (the seat lets go
    // first: get-off, Rider idle, unbind) stays where it was last drawn, same key, whatever else ended this frame.
    ridden_keys_.clear();
    for (const auto& [number, how] : shown) {
        if ((how == proto::kRideRiding || how == kShownSeat) && drawn_[number].real) {
            ridden_keys_[number] = drawn_[number].key;
        }
    }
    for (const auto& [number, d] : drawn_) {
        if (number >= 32 || (seated_ & (1u << number)) == 0 || shown.count(number) != 0 || d.key == 0 || !scene) {
            continue;
        }
        CoopSpawn::Copy c;
        c.key = d.key;
        c.actor = d.actor.empty() ? std::string(kHorse) : d.actor;
        c.position = d.position;
        c.rotation = d.rotation;
        c.real = d.real;
        c.setter = d.real;
        out.push_back(std::move(c));
        shown[number] = kShownKept;
    }
    for (auto& [number, how] : shown) {
        if (how == kShownKept) {
            drawn_[number].at_us = now_us;
        }
    }
    for (const auto& [number, how] : shown) {
        const auto had = shown_.find(number);
        const std::uint8_t before = had != shown_.end() ? had->second : std::uint8_t{0};
        if (before == how) {
            continue;
        }
        if (how == kShownKept) {
            changes_.push_back("P" + std::to_string(number) + "'s ride is over: their horse copy stays until their " +
                               "Link copy is off its seat (the game's get-off first)");
        } else if (how == kShownOff) {
            changes_.push_back("P" + std::to_string(number) + " got off on their screen (on foot " +
                               std::to_string(kGetOffUs / 1000) + " ms) while their game still says riding: " +
                               "the horse copy stands where they left her");
        } else if (how == kShownSeat) {
            changes_.push_back("P" + std::to_string(number) + " rides on their screen with no PLAYER_RIDE from " +
                               "their game: " + std::string(kHorse) + " under them at the seat (horse copy " +
                               CopyName(drawn_[number].real) + ")");
        } else if (how == proto::kRideRiding) {
            changes_.push_back("P" + std::to_string(number) + " rides " +
                               rides[number].message.horse + " (horse copy " +
                               CopyName(drawn_[number].real) + (before != 0 ? ", the same copy)" : ")"));
        } else {
            changes_.push_back("P" + std::to_string(number) + "'s " + rides[number].message.horse +
                               (before != 0 ? std::string(" waits, nobody on her (the same copy)")
                                            : " is here, nobody on her (horse copy " +
                                                  CopyName(drawn_[number].real) + ")"));
        }
    }
    for (const auto& [number, how] : shown_) {
        if (how != 0 && shown.count(number) == 0) {
            changes_.push_back("P" + std::to_string(number) +
                               (how != proto::kRideFree ? " off the horse (copy deleted)"
                                                        : "'s horse gone (copy deleted)"));
        }
    }
    // Not drawn this frame: the next time she is, she is put at once (no glide from a stale place).
    for (auto it = drawn_.begin(); it != drawn_.end();) {
        it = shown.count(it->first) != 0 ? std::next(it) : drawn_.erase(it);
    }
    shown_ = std::move(shown);
    return out;
}

void Rides::Refuse(std::uint8_t number) {
    std::uint32_t mount = 0;
    {
        std::lock_guard lock(mutex_);
        const auto it = rides_.find(number);
        mount = it != rides_.end() ? it->second.mount : 0;
    }
    // A seat-only copy has the mount its next ride gets (Plan): that one is refused too.
    const auto shown = shown_.find(number);
    if (shown != shown_.end() && shown->second == kShownSeat) {
        ++mount;
    }
    refused_[number] = mount;
    changes_.push_back("P" + std::to_string(number) + "'s horse copy was linked by our horse manager: deleted, not " +
                       "made again until their next ride (read guard)");
}

std::string Rides::CopyName(bool real) {
    return real ? "the game's " + std::string(kHorse) + ", brain held" : std::string(kHorseStandIn);
}

std::vector<std::string> Rides::Changes() {
    std::vector<std::string> out;
    out.swap(changes_);
    return out;
}

std::vector<std::string> Rides::Heard() {
    std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    out.swap(heard_);
    return out;
}

void Rides::SetSeat(const Vec3& offset) {
    if (!Finite(offset)) {
        return;
    }
    std::lock_guard lock(mutex_);
    seat_ = offset;
}

Vec3 Rides::Seat() {
    std::lock_guard lock(mutex_);
    return seat_;
}

} // namespace CoopRide

#ifdef LICHII_COOP

#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <limits>

#include <fmt/format.h>

#include "common/logging.h"
#include "core/core.h"
#include "core/memory.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_horse_hit.h"
#include "coop_pose.h"        // build-epona-seat-ride-verb-b0-0144: FindPlayer (our Link, for the probe's reads)
#include "coop_ride_probe.h"  // build-epona-seat-ride-verb-b0-0144: the read-only probe (Q1 + Q2)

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

// build-epona-seat-ride-verb-b0-0144: the application memory as a CoopPuppet::Guest, read only (the probe's reads).
class ProbeGuest final : public CoopPuppet::Guest {
public:
    explicit ProbeGuest(Core::Memory::Memory& memory) : memory_(memory) {}
    bool Read(u64 address, void* out, std::size_t size) override {
        if (address < 0x1000 || !memory_.IsValidVirtualAddressRange(address, size)) {
            return false;
        }
        memory_.ReadBlockUnsafe(address, out, size);
        return true;
    }
    bool Write(u64, const void*, std::size_t) override { return false; }

private:
    Core::Memory::Memory& memory_;
};

// WeRide: -1 not known, 0 on foot, 1 riding (set by Glue::Frame in a session, read by any thread).
std::atomic<int> g_we_ride{-1};
// OurEponaOut: -1 not known (not won, no session), 0 not on our list, 1 on it (Glue::Frame).
std::atomic<int> g_epona_out{-1};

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
            SetCopyHorseActors({});
            SetHorseHosts({});
            g_we_ride.store(-1, std::memory_order_relaxed);
            g_epona_out.store(-1, std::memory_order_relaxed);
            return;
        }
        main_ = main_base;
        // design-epona-native-seat-0144 P1: the copies are the game's own horse (LICHII_COOP_HORSE_SEAT), and each
        // one the director has live is known to every scan of ours (and the hold) before the walk below.
        rides_.SetNative(HorseSeatOn());
        if (rides_.Native()) {
            rides_.SetSeatPlayers(CoopPuppet::HorseSeatPlayers());
            auto live = CoopSpawn::TheDirector().Live();
            // (P3 (c): a stand-in under a pack puppet is no horse of the game's: never held, locked or refused)
            std::erase_if(live, [this](const auto& copy) { return rides_.StandInKey(copy.first); });
            for (const RefusedHorse& refused : TakeRefusedCopyHorses()) {
                for (const auto& t : PoseTargets(live)) {
                    if (t.actor == refused.actor) {
                        if (refused.unlockable) {
                            LOG_WARNING(Core, "coop: ride: P{}'s horse copy (actor {:#x}): her ride prompt would not "
                                              "switch off: deleted (a copy we cannot lock is not kept)",
                                        t.number, refused.actor);
                        } else {
                            LOG_WARNING(Core, "coop: ride: P{}'s horse copy (actor {:#x}) is linked by our horse "
                                              "manager: deleted (read guard, never expected)",
                                        t.number, refused.actor);
                        }
                        rides_.Refuse(t.number);
                    }
                }
            }
            SetCopyHorseActors(CopyHorses(live));
        }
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
                if ((m->flags & proto::kRideRiding) != 0) {
                    rides_.SetSeat(m->offset);  // fix-epona-ride-sync-0144: our own seat, measured on our horse
                }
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
        // build-epona-seat-ride-verb-b0-0144 (B0 probe, LICHII_COOP_HORSE_SEAT only): what our own Link holds near and
        // on Epona (main verb, links work+0x6d8 / +0x710, flag work+0xe58 bit 0, Rider state). Reads only.
        if (rides_.Native()) {
            ProbeOurs(system.ApplicationMemory(), main_base, own_position, riding);
        }
        // build-sync-epona-0144 P3: our own Epona on our list (riding her, or sent free), for the horse rescue.
        g_epona_out.store(owns_ ? ((rider_.Riding() || rider_.Free()) ? 1 : 0) : -1, std::memory_order_relaxed);
        // anim-sync-all P1: the horse we send PLAYER_RIDE for is a pose source too (every bone: her gears, head,
        // tail, saddle), so the others' copy of her moves as she does here.
        SetSource((rider_.Riding() || rider_.Free()) ? rider_.Horse() : 0);
        // anim-sync-all P3 (coop_horse_hit.h): our hits on their horses go out; theirs on ours are replayed on her.
        CoopHorseHitGame::Frame(session, (rider_.Riding() || rider_.Free()) ? rider_.Horse() : 0,
                                [this, now_us](std::uint8_t n) { return rides_.FlagsOf(n, now_us); });
        // Theirs: a horse under each riding puppet.
        if (!CoopPuppet::LivePuppets() && !drawing_ && CoopPuppet::HorseSeated() == 0) {
            SetHorseHosts({});
            return;
        }
        CoopSpawn::UseDirector();
        // design-epona-native-seat-0144 P3: a horse copy whose rider's Link copy is seated on it is kept until let go.
        rides_.SetSeated(rides_.Native() ? CoopPuppet::HorseSeated() : 0);
        auto copies = rides_.Plan(scene, local_event, CoopPuppet::Collect(session, server_now_us),
                                  CoopPuppet::LivePuppets(), now_us);
        for (const auto& line : rides_.Heard()) {
            LOG_INFO(Core, "coop: ride: {}", line);
        }
        for (const auto& line : rides_.Changes()) {
            LOG_INFO(Core, "coop: ride: {}", line);
        }
        drawing_ = !copies.empty();
        CoopSpawn::TheDirector().SetRides(main_base, std::move(copies));
        // P3: each ridden horse copy the director has made is the seat its rider's Link copy rides (HorseRideCall).
        std::map<std::uint8_t, u64> hosts;
        if (rides_.Native()) {
            const auto live = CoopSpawn::TheDirector().Live();
            for (const auto& [number, key] : rides_.RiddenKeys()) {
                const auto it = live.find(key);
                if (it != live.end() && it->second != 0) {
                    hosts[number] = it->second;
                }
            }
        }
        SetHorseHosts(hosts);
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
    // build-epona-seat-ride-verb-b0-0144: 'probe ours' while an Animal_Epona_Adult (not a copy of another player's) is
    // within CoopRideProbe::kNearM of our Link or we ride; on a change of any value, else every kOursEvery frames.
    void ProbeOurs(Core::Memory::Memory& memory, u64 main_base, const std::optional<Vec3>& own_position, bool riding) {
        ++probe_frame_;
        std::optional<float> nearest;
        if (own_position) {
            std::vector<HorseSeen> horses;
            Walk(memory, horses);
            DropCopies(horses, CopyHorseActors());
            for (const HorseSeen& h : horses) {
                const float d = Distance(h.position, *own_position);
                if (!nearest || d < *nearest) nearest = d;
            }
        }
        const bool active = riding || (nearest && *nearest <= CoopRideProbe::kNearM);
        if (!active) {
            probe_.Due(probe_frame_, false, {});
            return;
        }
        ProbeGuest guest(memory);
        const u64 link = CoopPose::FindPlayer(guest, main_base);
        const auto values = CoopRideProbe::ReadValues(
            [&guest](u64 a, void* out, std::size_t n) { return guest.Read(a, out, n); }, link);
        if (probe_.Due(probe_frame_, true, values)) {
            LOG_INFO(Core, "coop: ride: {}", CoopRideProbe::OursLine(values, nearest));
        }
    }

    // The horses on our actor list. Each actor's name is read anew on every walk (fix-epona-ride-sync-0144): kept by
    // address it went stale when an area's load put Epona at an address another actor had at the last walk (row 172,
    // coop_objects.cpp), and then she was never found: no PLAYER_RIDE, riding or free, for as long as she was out.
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
        std::size_t walked = 0;
        auto node = Get<u64>(memory, head);
        while (node && *node != 0 && *node != head && walked < kMaxWalk) {
            ++walked;
            const auto owner = Get<u64>(memory, *node + kNodeOwner);
            if (owner && *owner + kActorNode == *node) {
                const u64 a = *owner;
                const std::string name = Name(memory, a);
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
            }
            node = Get<u64>(memory, *node);
        }
        // design-epona-native-seat-0144 P1: another player's horse copy (the game's own horse) is never ours.
        DropCopies(out, CopyHorseActors());
    }

    // design-epona-native-seat-0144 P3: the horse each player's Link copy is to be seated on (0 for every other).
    void SetHorseHosts(const std::map<std::uint8_t, u64>& hosts) {
        for (std::uint8_t n = 1; n <= proto::kMaxPlayers && n < 32; ++n) {
            const auto it = hosts.find(n);
            CoopPuppet::SetHorseRideHost(n, it != hosts.end() ? it->second : 0);
        }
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
    CoopRideProbe::OursGate probe_;  // build-epona-seat-ride-verb-b0-0144
    u64 probe_frame_ = 0;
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

std::optional<bool> OurEponaOut() {
    const int v = g_epona_out.load(std::memory_order_relaxed);
    return v < 0 ? std::nullopt : std::optional<bool>(v == 1);
}

std::optional<bool> WeRide() {
    const int v = g_we_ride.load(std::memory_order_relaxed);
    return v < 0 ? std::nullopt : std::optional<bool>(v == 1);
}

} // namespace CoopRide

#endif  // LICHII_COOP
