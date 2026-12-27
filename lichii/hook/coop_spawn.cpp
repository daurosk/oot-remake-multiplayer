// SPDX-License-Identifier: GPL-3.0-or-later
//
// Things a player makes, shown in every game (coop_spawn.h, docs/spawns.md).
// Sync and Director need no emulator code and are tested in
// tests/lichii/spawn_test.cpp; the hook glue at the end is built into the
// emulator only (LICHII_COOP).

#include "coop_spawn.h"
#include "coop_seen.h"
#include "coop_body_count.h"  // row 953: the game's actor count and our live copies
#include "coop_caller_orders.h"

#include "coop_every.h"
#include "coop_frame_clock.h"  // row 392: the time the copies' places are for
#include "coop_pose.h"  // anim-sync-all P1: DrivesCopyActor
#include "coop_link_sound.h"  // row 343: NoteOurCastField
#include "coop_objects_sync.h"  // QuatOf
#include "coop_shot_reflect.h"
#include "coop_weapon_look.h"  // weapon looks P5: a copy's look keys

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>
#include <variant>

#include "coop/presence/show_delay.hpp"
#include "coop/protocol/spawn_guard.hpp"  // fix-spawn-grief-0144

namespace {
// Row 392: a copy's velocity is the slope of the path it is shown on, over this much of it.
constexpr std::uint64_t kSlopeUs = 10'000;
coop::protocol::Vec3 Slope(const coop::protocol::Vec3& now, const coop::protocol::Vec3& before) {
    coop::protocol::Vec3 v{};
    for (std::size_t i = 0; i < 3; ++i) {
        v[i] = (now[i] - before[i]) / (static_cast<float>(kSlopeUs) / 1e6f);
    }
    return v;
}
}  // namespace

// Row 392 (review): shots and held bombs are sampled up to every 33 ms (spawn Sync::kSampleEveryUs) and shown up to
// ShowDelay::kMaxUs late; the points kept must reach back past that, or the copy sits on its oldest point.
static_assert((CoopProjectiles::Track::kKeep - 1) * CoopSpawn::Sync::kSampleEveryUs >=
                  coop::presence::ShowDelay::kMaxUs + 4 * CoopSpawn::Sync::kSampleEveryUs,
              "Track::kKeep must cover the longest show delay");
static_assert(CoopProjectiles::HeldPath::kKeep == CoopProjectiles::Track::kKeep);

namespace CoopSpawn {

namespace proto = coop::protocol;

namespace {

struct Kind {
    std::string_view name;
    bool explodes;
    bool flies;
};
constexpr std::array<Kind, 11> kKinds{{
    {"Item_Bomb", true, true},
    {"Item_Bombchu", true, true},
    {"Item_DekuNut", false, true},
    {"Shootable_DekuSeed", false, true},
    {"NormalArrow", false, true},
    {"Weapon_Boomerang", false, true},
    {"Shootable_Hook", false, true},
    {"Shootable_HookLong", false, true},
    // Issue 151: a cast lure (always a stand-in, see StandInOnly).
    {"Weapon_Lure", false, true},
    {"Weapon_SinkingLure", false, true},
    // design-farore-puppet: Farore's Wind's point (our WarpMgr's actor). Flies = the server's projectile flag:
    // nobody else may own it, gone with its owner. No stand-in: the copy is the game's own actor, whose ELink user
    // plays the steady marker by itself (its always-trigger).
    {"FaroreWindWarpPoint", false, true},
}};

const Kind* Find(std::string_view name) {
    for (const Kind& k : kKinds) {
        if (k.name == name) {
            return &k;
        }
    }
    return nullptr;
}

float Distance(const Vec3& a, const Vec3& b) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

// From `p` to the nearest point between `a` and `b`.
float DistanceToLeg(const Vec3& a, const Vec3& b, const Vec3& p) {
    float along = 0.0f, length2 = 0.0f;
    for (int i = 0; i < 3; ++i) {
        along += (p[i] - a[i]) * (b[i] - a[i]);
        length2 += (b[i] - a[i]) * (b[i] - a[i]);
    }
    const float t = length2 > 0.0f ? std::clamp(along / length2, 0.0f, 1.0f) : 0.0f;
    return Distance({a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t}, p);
}

bool Finite(const Vec3& v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

// Main offsets (build e0f3ccfaf50065ae): docs/objects.md and docs/puppet.md.
constexpr std::uint64_t kActorComponents = 0x270;
constexpr std::uint64_t kComponentLife = 0x2b8;
constexpr std::uint64_t kLifeValue = 0x1c10;

template <typename T>
bool ReadValue(CoopPuppet::Guest& guest, std::uint64_t address, T& out) {
    return guest.Read(address, &out, sizeof(T));
}
template <typename T>
bool WriteValue(CoopPuppet::Guest& guest, std::uint64_t address, const T& value) {
    return guest.Write(address, &value, sizeof(T));
}

bool Gone(std::uint32_t state) {
    return state >= 7 && state <= 11;  // as the puppet director
}

// downed-move-0130-2: the engine's matrix setter main+0xc6fd60 hands a new place to the actor's physics body
// ([[actor+0x270]+0x50]) and, for an actor with none (no component table, or no physics there), stores it as the
// pending transform (+0x358 / +0x364) that the actor's calc applies over +0x31c / +0x328. So a copy with no body
// keeps a place only when that pending transform is written with it (as the puppets are, cc82743f0). Read the way
// the setter tests it; not read: not taken for bodyless (the bare place, as before).
bool Bodyless(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t parts = 0;
    if (!ReadValue(guest, actor + CoopPuppet::addr::kActorParts, parts)) {
        return false;
    }
    std::uint64_t physics = 0;
    return parts == 0 || (ReadValue(guest, parts + CoopPuppet::addr::kPartsPhysics, physics) && physics == 0);
}

std::string Hex(std::uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%#llx", static_cast<unsigned long long>(v));
    return buf;
}

// The name in an actor's AS slot 0, read as Director::NextPlay reads it
// (docs/puppet.md "Animation"); empty when it has none or it cannot be read.
std::string PlayingName(CoopPuppet::Guest& guest, std::uint64_t actor) {
    namespace addr = CoopPuppet::addr;
    std::uint64_t at = actor;
    for (const std::uint64_t step : addr::kControllerPath) {
        if (!ReadValue(guest, at + step, at) || at == 0) {
            return {};
        }
    }
    std::int32_t count = 0;
    std::uint64_t array = 0, slot0 = 0, name_at = 0;
    if (!ReadValue(guest, at + addr::kSlotCount, count) || count < 1 || !ReadValue(guest, at + addr::kSlots, array) ||
        array == 0 || !ReadValue(guest, array, slot0) || slot0 == 0 ||
        !ReadValue(guest, slot0 + addr::kSlotName, name_at) || name_at == 0) {
        return {};
    }
    std::array<char, 64> text{};
    if (!guest.Read(name_at, text.data(), text.size() - 1)) {
        return {};
    }
    return std::string(text.data(), strnlen(text.data(), text.size()));
}

// Row 390: goes off by a timer (CoopProjectiles::Info::fused: the bomb, not the bombchu, which runs until it
// hits), so only its samples carry our bombs' fuse and only its copy is blown on the owner's fuse.
bool Fused(std::string_view name) {
    const auto* info = CoopProjectiles::Find(name);
    return info != nullptr && info->fused;
}

} // namespace

bool IsShared(std::string_view name) {
    return Find(name) != nullptr || (CoopEnemyShots::On() && CoopEnemyShots::IsEnemyShot(name)) ||
           (CoopEnemyShots::On() && CoopEnemyShots::RocksOn() && CoopEnemyShots::IsTrailRock(name));  // fix-dmt-rocks-0144
}
bool Explodes(std::string_view name) {
    const Kind* k = Find(name);
    return k != nullptr && k->explodes;
}
// Issue 85: a hookshot tip's animation set draws its chain (ChainExtend in
// Weapon_Range_Hookshot.root.asb), so its copy plays the owner's animation too.
bool Animated(std::string_view name) {
    return Explodes(name) || name == "Shootable_Hook" || name == "Shootable_HookLong";
}
bool Flies(std::string_view name) {
    const Kind* k = Find(name);
    return (k != nullptr && k->flies) || CoopEnemyShots::IsEnemyShot(name);
}
bool OwnMade(std::string_view name) {
    return name == "FaroreWindWarpPoint";
}
std::string_view OwnMadeEffect(std::string_view actor, std::uint8_t flags) {
    if (!OwnMade(actor) || (flags & proto::object_spawn::settled) != 0) {
        return {};
    }
    return (flags & proto::object_spawn::arrived) != 0 ? "Farore_WarpMarker_Arrive" : "Farore_WarpMarker_Set";
}
bool IsBombFlower(std::string_view name) {
    return name.starts_with("Obj_BombFlower_A_0") || name.starts_with("Obj_BombFlower_Fruit");
}
std::optional<proto::RemoveReason> FlowerEnd(std::string_view animation) {
    if (animation == "Explode" || animation == "Regrow" || animation == "Regrow_Bomb") {
        return proto::RemoveReason::exploded;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------- Sync

void Sync::Receive(const proto::Message& message) {
    if (std::holds_alternative<proto::ObjectSpawn>(message) ||
        std::holds_alternative<proto::ObjectSample>(message) ||
        std::holds_alternative<proto::ObjectRemove>(message)) {
        std::lock_guard lock(inbox_mutex_);
        if (inbox_.size() < 1024) {
            inbox_.push_back(message);
        }
    } else if (const auto* d = std::get_if<proto::Damage>(&message);
               d != nullptr && d->cause == static_cast<std::uint8_t>(proto::DamageCause::reflected)) {
        // Row 177: another player sent one of our shots back (CoopShotReflect); the rest of DAMAGE is the
        // objects sync's.
        std::lock_guard lock(inbox_mutex_);
        if (inbox_.size() < 1024) {
            inbox_.push_back(message);
        }
    } else if (bomb_share_ && (std::holds_alternative<proto::HandoverAsk>(message) ||
                               std::holds_alternative<proto::HandoverState>(message) ||
                               std::holds_alternative<proto::ObjectOwner>(message) ||
                               std::holds_alternative<proto::BombAnswer>(message))) {
        // Phase 2: only with the bomb share on (coop_bomb_share.h).
        std::lock_guard lock(inbox_mutex_);
        if (bomb_inbox_.size() < 256) {
            bomb_inbox_.push_back(message);
        }
    }
}

std::vector<std::uint64_t> Sync::PoseSources() const {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> ours;  // made_at, address
    for (const auto& [address, m] : mine_) {
        if (m.missed == 0 && PoseStandIn(m.name)) {
            ours.emplace_back(m.made_at, address);
        }
    }
    std::sort(ours.begin(), ours.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<std::uint64_t> out;
    out.reserve(ours.size());
    for (const auto& o : ours) out.push_back(o.second);
    return out;
}

std::vector<CoopPose::CopyTarget> PoseTargetsOf(const std::map<std::uint64_t, std::uint8_t>& pose_of,
                                                const std::map<std::uint64_t, std::uint64_t>& live) {
    std::vector<CoopPose::CopyTarget> out;
    for (const auto& [key, number] : pose_of) {
        const auto it = live.find(key);
        if (number == 0 || it == live.end() || it->second == 0) continue;
        out.push_back(CoopPose::CopyTarget{number, it->second, key});
    }
    return out;
}

std::vector<Vec3> Sync::OwnLures() const {
    std::vector<Vec3> out;
    for (const auto& [address, m] : mine_) {
        if (CoopProjectiles::IsLure(m.name) && m.missed == 0) {
            out.push_back(m.position);
        }
    }
    return out;
}

void Sync::Reset() {
    scene_.clear();
    first_walk_ = true;
    old_.clear();
    first_own_.clear();
    mine_.clear();
    copies_.clear();
    copy_addresses_.clear();
    asks_.clear();
    local_.clear();
    impacts_.clear();  // issue 166: the old scene's sparks
    carriers_.clear();
    for (auto& [address, key] : our_fields_) {  // row 343: our casts went with the scene
        CoopLinkSound::NoteOurCastField(key, true);
    }
    our_fields_.clear();
    fields_.clear();
    takes_.Clear();
    releasing_.clear();
    launches_.clear();
    mouth_at_ = 0;
    blow_own_.clear();
    reflect_asks_.clear();
    announce_.Reset();
    if (bomb_share_) {
        CoopBombShare::TheOwnBombs().Clear();  // mine_ went with the scene
    }
    std::lock_guard lock(inbox_mutex_);
    inbox_.clear();
    bomb_inbox_.clear();
}

void Sync::Apply(std::uint64_t now_us) {
    std::vector<proto::Message> inbox;
    {
        std::lock_guard lock(inbox_mutex_);
        inbox.swap(inbox_);
    }
    for (const auto& m : inbox) {
        if (const auto* d = std::get_if<proto::Damage>(&m)) {
            // Row 177: our shot, sent back in another player's game (only DamageCause::reflected comes here).
            for (const auto& [address, own] : mine_) {
                if (own.id == d->id && d->player_number != proto::kPlayerSelf) {
                    reflect_asks_.push_back(ReflectAsk{address, own.name, d->player_number});
                    break;
                }
            }
            continue;
        }
        if (const auto* s = std::get_if<proto::ObjectSpawn>(&m)) {
            if (s->id.kind != proto::ObjectKind::made || !IsShared(s->actor) ||
                copies_.count(s->id) != 0 || !s->state.position || !Finite(*s->state.position)) {
                continue;
            }
            // fix-dmt-rocks-0144: a trail rock is shown only from our rock owner (another player, not us).
            if (CoopEnemyShots::IsTrailRock(s->actor) &&
                (rock_owner_ == 0 || s->id.maker != rock_owner_ || s->id.maker == rock_self_)) {
                continue;
            }
            // fix-spawn-grief-0144 (coop/protocol/spawn_guard.hpp): at most a maker's live count of shots (an old or
            // modified server lets a flood through); its live ones here are its copies not removed.
            {
                namespace guard = coop::protocol::spawn_guard;
                const std::size_t live = static_cast<std::size_t>(std::count_if(
                    copies_.begin(), copies_.end(),
                    [&](const auto& e) { return !e.second.removed && e.first.maker == s->id.maker; }));
                if (live >= guard::LimitsFor(guard::Kind::shot, false).live + 8) {
                    continue;
                }
            }
            Remote r;
            r.key = next_key_++;
            r.actor = s->actor;
            r.track.Add({s->state.time.server_time_us, *s->state.position,
                         s->state.velocity.value_or(Vec3{})});
            r.rotation = s->state.rotation;
            if (Fused(s->actor)) {  // row 390: a bombchu has no fuse (a bomb fuse sent with it is not its own)
                r.blow_at = CoopProjectiles::BlowAt(s->state.time.server_time_us, s->state.fuse);
            }
            r.got_us = now_us;
            r.player = s->id.maker;
            // Issue 169: pulled out of the bag, so held from its first sample.
            r.held = Explodes(s->actor) && s->state.state &&
                     (*s->state.state & proto::object_state::held) != 0;
            r.loose_at = r.held ? 0 : s->state.time.server_time_us;
            r.held_path.Add({s->state.time.server_time_us, *s->state.position, {}});
            r.animation = s->state.animation;
            r.animation_at = s->state.time.server_time_us;
            r.effect = std::string(OwnMadeEffect(s->actor, s->flags));  // design-farore-puppet: played once
            r.rogue_effect = (s->flags & proto::object_spawn::effect) != 0;  // Trial of Courage P1b (N4)
            r.look = s->state.shot_look.value_or(0);  // weapon looks P5: its owner's look keys
            copies_.emplace(s->id, std::move(r));
        } else if (const auto* p = std::get_if<proto::ObjectSample>(&m)) {
            auto it = copies_.find(p->id);
            if (it == copies_.end() || it->second.removed || !p->state.position ||
                !it->second.track.Add({p->state.time.server_time_us, *p->state.position,
                                       p->state.velocity.value_or(Vec3{})})) {
                continue;
            }
            Remote& r = it->second;
            r.epoch = p->epoch;  // phase 2: what a BOMB_TAKE names
            if (p->player_number != proto::kPlayerSelf) {
                r.player = p->player_number;  // #239: its sender's show delay
            }
            if (p->state.rotation) {
                r.rotation = p->state.rotation;
            }
            if (p->state.shot_look) {
                r.look = *p->state.shot_look;  // weapon looks P5 (a made one's bits may come in a later sample)
            }
            if (const auto at = Fused(r.actor) ? CoopProjectiles::BlowAt(p->state.time.server_time_us, p->state.fuse)
                                               : std::nullopt) {
                r.blow_at = at;  // the owner's latest word on its fuse
            }
            r.got_us = now_us;
            // Issue 169: held or let go, and the fuse's animation.
            if (p->state.state && Explodes(r.actor)) {
                const bool held = (*p->state.state & proto::object_state::held) != 0;
                if (held != r.held) {
                    Rekey(r, held);
                    r.loose_at = held ? 0 : p->state.time.server_time_us;
                }
            }
            r.held_path.Add({p->state.time.server_time_us, *p->state.position, {}});
            if (p->state.animation) {
                r.animation = p->state.animation;
                r.animation_at = p->state.time.server_time_us;
            }
        } else if (const auto* g = std::get_if<proto::ObjectRemove>(&m)) {
            auto it = copies_.find(g->id);
            if (it == copies_.end() || it->second.removed) {
                continue;
            }
            Remote& r = it->second;
            r.way = r.track.Empty() ? Vec3{} : r.track.Last().velocity;
            r.track.Stop(Finite(g->position) ? g->position : r.Position());
            r.removed = g->reason;
            r.got_us = now_us;
        }
    }
}

void Sync::Tick(const std::string& scene, std::uint8_t self, std::uint64_t now_us,
                const std::vector<Seen>& seen,
                const std::map<std::uint64_t, std::uint64_t>& copies_live,
                std::vector<proto::Message>& send, std::vector<Copy>& copies) {
    if (scene != scene_) {
        // The server lets go of everything made in the old scene.
        Reset();
        scene_ = scene;
    }
    Apply(now_us);
    flights_.clear();
    turns_.clear();
    made_up_.clear();
    doom_.clear();
    decided_.clear();
    blow_own_.clear();
    bomb_notes_.clear();
    own_notes_.clear();
    if (bomb_share_) {
        Bombs(self, now_us, send);  // phase 2: may doom one of ours (handed on)
    }
    // Issue 169: how fast our Link moves, so a bomb moving with him is held.
    link_velocity_ = {};
    if (link_ && Finite(*link_)) {
        if (link_before_ && now_us > link_before_at_) {
            const float dt = float(now_us - link_before_at_) / 1e6f;
            for (int i = 0; i < 3; ++i) {
                link_velocity_[i] = ((*link_)[i] - (*link_before_)[i]) / dt;
            }
        }
        link_before_ = link_;
        link_before_at_ = now_us;
    } else {
        link_before_.reset();
    }

    for (Carrier& c : carriers_) {  // issue 166: ours too, never a new shot of this game's
        if (const auto it = copies_live.find(c.key); it != copies_live.end() && it->second != 0) {
            c.address = it->second;
            copy_addresses_.insert(c.address);
        }
    }
    SettleAsks(copies_live, now_us);
    for (auto& [id, r] : copies_) {
        if (const auto it = copies_live.find(r.key); it != copies_live.end() && it->second != 0) {
            r.address = it->second;
            copy_addresses_.insert(r.address);
            r.live = true;
        } else if (r.live && !r.blasted && !r.in_our_round && Explodes(r.actor) &&  // (a stand-in's going is no blast)
                   (!r.removed || *r.removed == proto::RemoveReason::exploded)) {
            // Our copy bomb went off by itself (its own fuse, or a hit): its
            // blast may hurt this game's enemies. Not one the owner removed
            // as gone: the director deleted that one, nothing went off.
            CoopProjectiles::TheBlasts().Add(r.track.At(now_us, false), now_us);
            r.blasted = true;
        }
    }
    if (bomb_share_) {
        Adopt(now_us);  // phase 2: a handed copy becomes ours before the walk
        MouthTakes(now_us, send);
    }

    std::set<std::uint64_t> on_list;
    for (const Seen& s : seen) {
        on_list.insert(s.address);
    }
    if (first_walk_) {
        // Already there when we came: not made by anyone now. design-farore-puppet: but an OwnMade actor that is
        // not one of our copies (the sync's own, or after a Reset in the same scene the director's live ones) is
        // our own game's: ours, sent as already there (settled) or as where our Link came out of a warp (arrived).
        std::set<std::uint64_t> live_copies;
        for (const auto& [key, address] : copies_live) {
            if (address != 0) {
                live_copies.insert(address);
            }
        }
        old_.clear();
        for (const Seen& s : seen) {
            if (!OwnMade(s.name) || copy_addresses_.count(s.address) != 0 || live_copies.count(s.address) != 0) {
                old_.insert(s.address);
                continue;
            }
            const bool near = link_ && Finite(*link_) && Finite(s.position);
            const float away = near ? Distance(*link_, s.position) : -1.0f;
            const bool arrived = near && away <= kArrivedAtLinkM;
            first_own_[s.address] = arrived ? proto::object_spawn::arrived : proto::object_spawn::settled;
            char line[160];
            if (near) {
                std::snprintf(line, sizeof(line), "%s at the first walk, our Link %.1f m away: %s", s.name.c_str(),
                              double(away), arrived ? "arrived" : "settled");
            } else {
                std::snprintf(line, sizeof(line), "%s at the first walk, our Link not known: settled",
                              s.name.c_str());
            }
            own_notes_.emplace_back(line);
        }
        first_walk_ = false;
    }

    for (const Seen& s : seen) {
        if (s.flower) {
            // Row 332: a bomb flower's fruit is placed (on the list since the first walk). It is ours from
            // our Link's lift (its own animation says Lifted, beside our Link) until it goes off or grows
            // back on its plant; the others see it as an Item_Bomb in our puppet's hands, thrown, exploding.
            const auto it = mine_.find(s.address);
            const bool ours = it != mine_.end() && it->second.flower;
            const std::string_view anim = s.animation ? std::string_view(s.animation->name) : std::string_view{};
            if (!ours) {
                if (self == 0 || !Finite(s.position) || CoopProjectiles::HeldByAnimation(anim) != true ||
                    !CoopBombShare::NearOurLink(link_, s.position)) {
                    continue;
                }
                old_.erase(s.address);  // made ours below, as a new one
                bomb_notes_.push_back("lifted a bomb flower: shared as a bomb");
            } else if (const auto end = FlowerEnd(anim)) {
                proto::ObjectRemove out;
                out.id = it->second.id;
                out.reason = *end;
                out.epoch = it->second.epoch;
                // Explode: where it is now; grown back: where it last was before (its plant is elsewhere).
                out.position = anim == "Explode" && Finite(s.position) ? s.position : it->second.position;
                send.emplace_back(out);
                mine_.erase(it);
                old_.insert(s.address);  // back on its plant: nobody's until the next lift
                continue;
            }
        }
        if (bomb_share_ && CoopBombShare::IsBomb(s.name) && copy_addresses_.count(s.address) != 0) {
            // Phase 2: our Link lifted the copy of another player's bomb: our Link's Lifter holds it
            // (bomb-putaway-0131, the game's own word: Director::LiftedByUs), or the copy's own animation says
            // Lifted while its owner's does not, beside our own Link, its place known.
            for (auto& [id, r] : copies_) {
                if (r.address != s.address || !r.live) {  // (not on a guess: it may be our own bomb in our hands)
                    continue;
                }
                const bool lifted = CoopBombShare::TakenByOurLift(
                    lifted_by_us_.count(r.key) != 0,
                    s.animation ? CoopProjectiles::HeldByAnimation(s.animation->name) : std::nullopt, r.held,
                    CoopBombShare::NearOurLink(link_, s.position));
                if (lifted) {
                    r.mouth = false;  // in our Link's hands now, whatever our boss asked for (MouthTakes)
                }
                if (!lifted) {
                    r.refused = false;
                } else if (!r.removed && !r.taking && !r.refused && !r.adopt) {
                    if (auto take = takes_.Lifted(id, r.epoch, now_us)) {
                        send.emplace_back(*take);
                        r.taking = true;
                        bomb_notes_.push_back("lifted the copy #" + Hex(id.value) + ": BOMB_TAKE epoch " +
                                              std::to_string(r.epoch) +
                                              (lifted_by_us_.count(r.key) != 0 ? " (our Lifter holds it)"
                                                                               : " (its animation)"));
                    }
                }
                break;
            }
        }
        if ((old_.count(s.address) != 0 && !s.flower) || copy_addresses_.count(s.address) != 0 ||
            !Finite(s.position)) {
            continue;
        }
        if (auto it = mine_.find(s.address); it != mine_.end() && it->second.name == s.name) {
            Own& m = it->second;
            m.look = LookOf(s.address, m);  // (weapon looks P5: a made one's bits may come a walk late)
            const double dt = double(now_us - m.seen_at) / 1e6;
            const Vec3 before = m.velocity;
            if (dt > 0.0) {
                for (int i = 0; i < 3; ++i) {
                    m.velocity[i] = float((s.position[i] - m.position[i]) / dt);
                }
            }
            m.position = s.position;
            if (s.rotation) {
                m.rotation = CoopObjects::QuatOf(*s.rotation);
            }
            if (dt > 0.0) {
                const Vec3& v = m.velocity;
                const float speed = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                m.top_speed = std::max(m.top_speed, speed);
                // Only steps that start at or after the shot: Shots() runs
                // before this walk with the same now_us, so the step that
                // holds the let-go (seen_at before shot_at) is left out.
                if (m.shot_at && m.seen_at >= *m.shot_at) {
                    m.shot_top_speed = std::max(m.shot_top_speed, speed);
                }
            }
            // Issue 166: a seed off a wall. Its turn is sent at once, so
            // the copies bounce where the owner's did, not a sample later.
            const auto* info = CoopProjectiles::Find(m.name);
            const bool bounced = dt > 0.0 && info != nullptr && info->ballistic &&
                                 CoopProjectiles::Bounced(before, m.velocity);
            if (bounced) {
                ++m.bounces;
            }
            if (const float d = Distance(m.position, m.made_position); d > m.far) {
                m.far = d;
                m.far_at = m.position;
                m.far_stood = 0;
            } else if (dt > 0.0) {
                ++m.far_stood;
                // Row 164 follow-up: a boomerang or hookshot turned (came back, or its tip stood in what it hit or
                // held): its hit for a boss copy now, while the copy's skipped stun is still within its look-back.
                if (!m.turn_seen && !m.made_up && m.far >= kReturnShotMinFarM && IsReturnShot(m.name) &&
                    (m.far - d >= kReturnShotTurnM || m.far_stood >= kReturnShotStoodSteps)) {
                    m.turn_seen = true;
                    turns_.push_back(m.far_at);
                }
            }
            m.seen_at = now_us;
            m.missed = 0;
            m.animation = s.animation;
            if (s.actor_id != CoopLiftPlayer::held::kNoId) {
                m.actor_id = s.actor_id;  // row 390: our Lifter's word on its hold (Hands)
            }
            if (s.vtable != 0) {
                m.vtable = s.vtable;  // phase 2: for a blow or a delete
            }
            Hands(m, false);
            // fix-owner5b-u4 (owner: "bombchus go through puppets"): our bombchu out of the hands that touches another
            // player's drawn puppet goes off there by the game's own explosion (life 0, the vtable checked), once; the
            // puppet has no body or (PvP off) sensor for the game's own touch. Its remove says exploded (below).
            if (CoopBombShare::IsBombchu(m.name) && !m.held && !m.blown && !m.taken && m.vtable != 0) {
                for (const auto& [player, feet] : puppet_places_) {
                    if (CoopBombShare::ChuTouches(m.position, feet)) {
                        blow_own_.push_back({s.address, m.vtable});
                        m.blown = true;
                        m.touched = true;
                        bomb_notes_.push_back("our bombchu #" + Hex(m.id.value) + " touched P" +
                                              std::to_string(player) + "'s puppet: blown (the game's own explosion)");
                        break;
                    }
                }
            }
            MakeUpFlight(m, now_us);
            // A made-up flight is sent in place of the place, which stays
            // in the sling.
            const Vec3 at = m.made_up ? ShotPlace(m, now_us) : m.position;
            const Vec3 velocity =
                m.made_up ? (now_us - *m.shot_at < kShotFlightUs ? m.shot_velocity : Vec3{})
                          : m.velocity;
            const bool moved = Distance(at, m.sent_position) > 0.01f;
            // Issue 169: a change of hands goes at once; a held or animated
            // bomb goes at the full rate (its fuse's frames, the hands' moves).
            // Issue 166: a bounce goes at once too.
            const bool hands_changed = m.held != m.sent_held;
            const bool busy = m.held || m.animation.has_value();
            if (hands_changed || (bounced && !m.made_up) ||
                (now_us - m.sent_at >= kSampleEveryUs &&
                 (moved || busy || now_us - m.sent_at >= kStillEveryUs))) {
                proto::ObjectSample out;
                out.id = m.id;
                out.epoch = m.epoch;  // 0 unless handed to us (phase 2)
                out.state.time = {now_us, ++m.sequence};
                out.state.position = at;
                out.state.velocity = velocity;
                out.state.rotation = m.rotation;
                if (Explodes(m.name)) {
                    if (Fused(m.name)) {  // row 390: never our bombs' fuse on a bombchu
                        out.state.fuse = FuseOf(m, now_us);
                    }
                    out.state.state = m.held ? proto::object_state::held : std::uint8_t{0};
                }
                if (Animated(m.name)) {
                    out.state.animation = m.animation;
                }
                if (m.look != 0) out.state.shot_look = m.look;  // weapon looks P5 (a late joiner's copy too)
                send.emplace_back(std::move(out));
                m.sent_at = now_us;
                m.sent_position = at;
                m.sent_held = m.held;
            }
            continue;
        }
        const bool enemy_shot = CoopEnemyShots::IsEnemyShot(s.name);
        // fix-dmt-rocks-0144: a trail rock goes the enemy shots' way, its maker the trail's rock owner.
        const bool rock = CoopEnemyShots::IsTrailRock(s.name);
        if (enemy_shot || rock) {
            // A copy enemy here fires its own shot next to the owner's copy
            // shot: never claimed by place, only by the director's report.
            auto local = local_.find(s.address);
            if (local != local_.end() && local->second.name != s.name) {
                local_.erase(local);  // a new actor at an old address
                local = local_.end();
            }
            if (local == local_.end()) {
                const auto verdict = self == 0 ? CoopEnemyShots::Verdict::keep
                                     : rock    ? CoopEnemyShots::DecideRock(self, rock_owner_)
                                               : CoopEnemyShots::Decide(s.name, s.position, shooters_);
                decided_.push_back({s.name, s.position, verdict});
                if (verdict != CoopEnemyShots::Verdict::send) {
                    local = local_.emplace(s.address, Local{s.name, verdict, 0, s.vtable, false}).first;
                }
            }
            if (local != local_.end()) {
                Local& l = local->second;
                ++l.walks;
                if (l.verdict == CoopEnemyShots::Verdict::hide && hide_ && !l.doomed &&
                    l.walks >= kDoomWalks && l.vtable != 0) {
                    doom_.push_back({s.address, l.vtable});
                    l.doomed = true;
                }
                continue;
            }
        }
        // A copy the director made but has not reported yet: the nearest
        // unclaimed copy of that name. Trial of Courage P1b: never one our Effect Runner made (ours, below).
        const bool runner = runner_made_.count(s.address) != 0;
        // (row 332: a lifted bomb flower is ours, never another player's copy)
        bool claimed = !enemy_shot && !rock && !s.flower && !runner && ClaimAsked(s);
        for (Carrier& c : carriers_) {  // issue 166: made, not reported yet
            if (!claimed && !runner && !enemy_shot && !s.flower && c.address == 0 && c.actor == s.name &&
                Distance(c.position, s.position) < kClaimDistance) {
                c.address = s.address;
                copy_addresses_.insert(s.address);
                claimed = true;
            }
        }
        if (claimed || self == 0) {
            continue;
        }
        // Ours.
        if (counter_ == 0) {
            counter_ = now_us;  // ids stay unique across reconnects
        }
        Own m;
        m.id = {proto::ObjectKind::made, self, ++counter_};
        m.name = s.name;
        m.position = m.sent_position = m.made_position = s.position;
        m.seen_at = m.sent_at = now_us;
        m.made_at = now_us;
        if (s.rotation) {
            m.rotation = CoopObjects::QuatOf(*s.rotation);
        }
        m.animation = s.animation;
        m.vtable = s.vtable;
        m.flower = s.flower;
        m.actor_id = s.actor_id;  // row 390
        m.rogue_effect = runner;  // Trial of Courage P1b
        if (bomb_share_ && CoopBombShare::IsBomb(s.name) && !s.flower) {
            CoopBombShare::TheOwnBombs().Note(m.id, true);  // its HANDOVER_ASK is ours to answer
        }
        Hands(m, true);
        proto::ObjectSpawn out;
        out.id = m.id;
        out.actor = s.name;
        out.flags = Flies(s.name) ? proto::object_spawn::projectile : 0;
        if (m.rogue_effect) {
            out.flags |= proto::object_spawn::effect;  // P1b: a run's effect actor (design N4 on the copies)
        }
        if (const auto first = first_own_.find(s.address); first != first_own_.end()) {
            out.flags |= first->second;  // design-farore-puppet: was there at the first walk (else: just set)
            first_own_.erase(first);
        } else if (OwnMade(s.name)) {
            // fix-farore-point-far-0152: made again by the game after the first walk (kJustSetAtLinkM), not just set.
            const bool known = link_ && Finite(*link_) && Finite(s.position);
            const float away = known ? Distance(*link_, s.position) : -1.0f;
            if (!known || away > kJustSetAtLinkM) {
                out.flags |= proto::object_spawn::settled;
                char line[160];
                std::snprintf(line, sizeof(line), "%s after the first walk, our Link %.1f m away (-1: not known): settled",
                              s.name.c_str(), double(away));
                own_notes_.emplace_back(line);
            }
        }
        out.state.time = {now_us, 0};
        out.state.position = s.position;
        out.state.velocity = Vec3{};
        out.state.rotation = m.rotation;
        if (Explodes(s.name)) {
            if (Fused(s.name)) {  // row 390: never our bombs' fuse on a bombchu
                out.state.fuse = fuse_.Left(0);  // known once one of ours went off
            }
            out.state.state = m.held ? proto::object_state::held : std::uint8_t{0};
        }
        if (Animated(s.name)) {
            out.state.animation = m.animation;
        }
        m.look = LookOf(s.address, m);  // weapon looks P5: the keys its copies wear
        if (m.look != 0) out.state.shot_look = m.look;
        m.sent_held = m.held;
        send.emplace_back(std::move(out));
        mine_[s.address] = std::move(m);
    }

    // Issue 133 (whose hit): an enemy's hit record naming one of these is our hit, also just after it went.
    const std::uint64_t steady_us = CoopEvery::NowUs();
    // PvP gap 8: with its made object id, so a hit of it on a player's _Pvp copy is sent as a strike that names it.
    for (const auto& [address, m] : mine_) {
        if (on_list.count(address) != 0) {
            CoopProjectiles::OwnShots::Shot what;
            what.made = m.id;
            const auto* info = CoopProjectiles::Find(m.name);
            what.blast = info != nullptr && info->blasts;
            if (info != nullptr) {
                what.cause = static_cast<std::uint8_t>(CoopProjectiles::CauseOf(info->kind));  // as CoopPvp::OwnShot
            }
            CoopProjectiles::TheOwnShots().Note(address, steady_us, what);
        }
    }
    for (auto& [address, m] : mine_) {
        // Phase 2: a bomb handed to us goes off on its owner's fuse, through
        // the game's own explosion (the director sets its life to 0).
        if (m.taken && m.blow_at && !m.blown && now_us >= *m.blow_at && on_list.count(address) != 0) {
            m.blown = true;
            if (m.vtable != 0) {
                blow_own_.push_back({address, m.vtable});
            }
            bomb_notes_.push_back("our taken bomb #" + Hex(m.id.value) + ": fuse out, blown" +
                                  (m.vtable != 0 ? "" : " (no vtable: left to its own fuse)"));
        }
    }
    for (auto it = mine_.begin(); it != mine_.end();) {
        if (on_list.count(it->first) != 0 || ++it->second.missed < kGoneWalks) {
            ++it;
            continue;
        }
        const Own& m = it->second;
        const std::uint64_t lived = now_us - m.made_at;
        proto::ObjectRemove out;
        out.id = m.id;
        if (const auto* info = CoopProjectiles::Find(m.name)) {
            const Vec3& v = m.velocity;
            out.reason = CoopProjectiles::GoneReason(*info, lived,
                                                     std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]));
        } else {
            out.reason = proto::RemoveReason::gone;
        }
        if (m.made_up && out.reason == proto::RemoveReason::hit) {
            // A made-up flight's end is a guess: the copies are not held there
            // (issue 166 landing), they go at once.
            out.reason = proto::RemoveReason::gone;
        }
        if (m.taken) {
            // Phase 2: gone with the pouch's count up by one before its fuse
            // ran out here, it was stashed (the game's own put-away, row 308);
            // otherwise lit, it went off (on the fuse handed to us, or a hit).
            const bool lit = m.blow_at.has_value();
            const auto otherwise = m.blown || lit ? proto::RemoveReason::exploded : out.reason;
            out.reason = CoopBombShare::GoneReason(true, m.blown, pouch_.RoseNear(now_us), otherwise);
            bomb_notes_.push_back("our taken bomb #" + Hex(m.id.value) + " gone, reason " +
                                  std::to_string(static_cast<int>(out.reason)));
        } else if (m.rogue_effect && Explodes(m.name)) {
            // Trial of Courage P1b: the Runner's bomb is set off on its first live frame (a bombchu runs until it
            // hits): exploded however young, so every copy goes off where it did.
            out.reason = proto::RemoveReason::exploded;
        } else if (m.touched) {
            // fix-owner5b-u4: blown at a puppet's touch (above): exploded however young (GoneReason says gone under
            // kExplodeMinUs, which deletes the copies with no blast).
            out.reason = proto::RemoveReason::exploded;
        } else if (CoopBombShare::Stashed(m.name, m.flower,
                                          (CoopBombShare::IsBombchu(m.name) ? chu_pouch_ : pouch_).RoseNear(now_us))) {
            // Row 390: our own bomb put back in the bag (the game's put-away: the pouch's count rose by one as it
            // went). Picked up, so every copy is deleted, never blown; and no life for the fuse clock (rc4 A: the
            // put-aways' 1.88-3.40 s taught it a 1.99 s fuse while thrown bombs lived ~5.1 s: copies went early).
            // fix-owner5b-u4 (owner5b P1 26506 "gone (reason 2) after 5049 ms", P2 41230 "copy 7 exploded"): a
            // bombchu too, by its own pouch's count.
            out.reason = proto::RemoveReason::picked_up;
            bomb_notes_.push_back(std::string(CoopBombShare::IsBombchu(m.name) ? "our bombchu #" : "our bomb #") +
                                  Hex(m.id.value) + " put away after " + std::to_string(lived / 1000) +
                                  " ms: picked up (no explosion)");
        } else if (out.reason == proto::RemoveReason::exploded && CoopProjectiles::Find(m.name)->fused &&
                   !m.flower && !(mouth_at_ != 0 && now_us - mouth_at_ < 1'000'000)) {
            // (not one gone while our King Dodongo sucks bombs in: eaten, its life is no fuse)
            fuse_.Lived(lived);  // the game's fuse, for our next bombs' copies
        }
        if (bomb_share_) {
            CoopBombShare::TheOwnBombs().Note(m.id, false);
        }
        out.epoch = m.epoch;
        out.position = m.made_up ? ShotPlace(m, now_us) : m.position;
        send.emplace_back(out);
        flights_.push_back({m.id, m.name, lived, m.far, m.top_speed, out.reason,
                            m.shot_at.has_value(), m.made_up, m.bounces, m.far_at, m.turn_seen, m.position,
                            link_ ? std::optional<float>(m.position[1] - (*link_)[1]) : std::nullopt});
        it = mine_.erase(it);
    }
    // Addresses the game may give to a new actor later.
    std::erase_if(old_, [&](std::uint64_t a) { return on_list.count(a) == 0; });
    std::erase_if(first_own_, [&](const auto& f) { return on_list.count(f.first) == 0; });
    std::erase_if(copy_addresses_, [&](std::uint64_t a) { return on_list.count(a) == 0; });
    std::erase_if(local_, [&](const auto& l) {
        return on_list.count(l.first) == 0 || copy_addresses_.count(l.first) != 0;
    });

    for (auto it = copies_.begin(); it != copies_.end();) {
        Remote& r = it->second;
        const std::uint64_t age = now_us - r.got_us;
        if ((r.removed && age > 2'000'000) || (!r.removed && age > kCopyLifeUs)) {
            it = copies_.erase(it);
            continue;
        }
        const auto* info = CoopProjectiles::Find(r.actor);
        // The owner's bomb goes off now by its fuse: so does ours, without
        // waiting one network delay for its remove.
        const bool due = !r.removed && r.blow_at && now_us >= *r.blow_at;
        if (due && !r.blasted) {
            ++blown_on_time_;
        }
        // audit-minigames-coop-0152: during our own bowling round another player's bombchu is a stand-in (no body, no
        // blast: it must not hit our targets). It changes kind when the round starts or ends, not once it is gone
        // (one gone before our director made it still takes the round's word: no blast).
        if ((!r.removed || r.address == 0) && CoopBombShare::IsBombchu(r.actor) && r.in_our_round != own_bowling_) {
            r.in_our_round = own_bowling_;
            if (!r.held) {
                Rekey(r, false);
            }
        }
        const bool explode =
            !r.in_our_round && (due || (r.removed && *r.removed == proto::RemoveReason::exploded));
        if (explode && r.mouth) {
            r.taking = false;  // it went off at its thrower's before it was ours: blown there, as without the take
        }
        if (explode && r.held) {
            // Issue 169: it went off in the owner's hands. The held stand-in
            // cannot explode: the game's own bomb is made there, then blown.
            Rekey(r, false);
            r.explode_once_made = true;
        }
        // Row 501 F3a (design-fix-501 F3 a2): the stand-in or game-bomb choice is made at create; a bomb pulled while
        // its holder stood parked kept the stand-in (no Lifter can hold it) for the whole hold. Once its holder is
        // their real Player for it (F3a) and ready to hold, it is made again as the game's Item_Bomb (the create
        // picks it now: HeldBombIsGameBomb), which their Lifter then takes arms first (F1). Never back.
        if (CoopLiftPlayer::object_hold::RemakeAsGameBomb(
                r.held, held_stand_ins_.count(r.key) != 0,
                CoopPuppet::HoldsBombAsRealPlayer(r.player) && CoopPuppet::ObjectHoldReady(r.player),
                r.removed.has_value() || r.taking || explode || r.explode_once_made)) {
            bomb_notes_.push_back("bomb copy " + std::to_string(r.key) + " of P" + std::to_string(r.player) +
                                  ": held as the stand-in, its holder's real Player is ready now: made again as "
                                  "the game's Item_Bomb (row 501)");
            held_stand_ins_.erase(r.key);
            Rekey(r, true);
        }
        Copy c;
        c.key = r.key;
        c.actor = r.actor;
        if (info != nullptr) {
            c.look_keys = CoopWeaponLook::ShotKeyBits(info->kind, r.look);  // weapon looks P5
        }
        // anim-sync-all P2: another player's hookshot tip (its model draws the whole chain, PoseStandIn) takes its
        // owner's poses of that skeleton; every other shot copy (seed, arrow, lure, boomerang) and a held copy (the
        // bomb stand-in) is no pose target.
        if (!r.held && PoseStandIn(r.actor)) c.pose_of = r.player;
        // #239: as late as its sender's puppet (that player's show delay; 100 ms on a LAN, as before).
        const std::uint64_t behind = std::max(CoopProjectiles::Track::kBehindUs, CoopShowDelay::Us(r.player));
        const std::uint64_t held_behind = std::max(CoopProjectiles::kHeldBehindUs, CoopShowDelay::Us(r.player));
        if ((r.held || r.explode_once_made) && !r.held_path.Empty()) {
            // Issue 169: in the puppet's hands, shown as late as the puppet
            // (and blown up there when it went off in them).
            c.position = r.held_path.At(now_us - std::min(now_us, held_behind));
            // Row 392: and how fast that place moves (the path's own slope), so the director follows it each frame.
            c.velocity = Slope(c.position, r.held_path.At(now_us - std::min(now_us, held_behind + kSlopeUs)));
        } else if (explode) {
            // Goes off where the owner's did, at the owner's moment.
            c.position = r.track.At(now_us, info != nullptr && info->ballistic);
        } else {
            // Smooth shots: the owner's path as late as the puppet, between
            // its samples, so the copy flies in even steps.
            c.position = r.track.Shown(now_us, info != nullptr && info->ballistic, behind);
            if (now_us > kSlopeUs) {
                c.velocity = Slope(c.position,
                                   r.track.Shown(now_us - kSlopeUs, info != nullptr && info->ballistic, behind));
            }
        }
        if (r.rotation) {
            c.rotation = CoopPuppet::QuatToMatrix(*r.rotation);
        }
        c.setter = setter_;
        c.held = r.held || r.in_our_round;
        if (r.held) {
            c.holder = r.player;  // row 414 step 2
        }
        c.yields_to_lift =
            CoopBombShare::YieldsToLift(bomb_share_, r.actor, r.held, r.taking && !r.mouth, r.refused,
                                        r.removed.has_value());
        if (r.animation) {
            proto::Animation a = *r.animation;
            // As late as its place (issue 85): a flying hook's tip is shown `behind` late (Track::Shown above),
            // so its chain animation is too; else the chain ran up to 600 ms ahead of the tip it hangs from.
            // Only the hook and boomerang copies: every other shot keeps its old timing.
            const bool chained = r.actor == "Shootable_Hook" || r.actor == "Shootable_HookLong" ||
                                 r.actor == "Weapon_Boomerang";
            const std::int64_t late = r.held              ? std::int64_t(held_behind)
                                      : explode || !chained ? 0
                                                            : std::int64_t(behind);
            const std::int64_t age = std::int64_t(now_us) - std::int64_t(r.animation_at) - late;
            a.frame = CoopObjects::FrameAfter(a.frame, a.rate, age);
            c.animation = std::move(a);
        }
        // (taken for our boss's mouth: it flies on along its owner's path until it is ours, Adopt)
        if (r.taking && !r.mouth) {
            // Phase 2: our Link holds it now (the game's lift); not pulled back
            // to the owner's place, nor its animation played over the lift.
            c.place = false;
            c.setter = false;
            c.animation.reset();
            c.velocity.reset();
        }
        const auto live_it = copies_live.find(r.key);
        const bool made = live_it != copies_live.end() && live_it->second != 0;
        // Issue 166: a shot that hit something is seen landing there (the
        // track is stopped at the owner's last place) before it goes.
        // Smooth shots: a copy is shown Track::kBehindUs late, so any copy
        // the owner removed (hit or gone) is kept that much longer: it
        // reaches the hit spot (or the hand) first, then gets its full hold.
        const bool hit = r.removed && *r.removed == proto::RemoveReason::hit && info != nullptr;
        const std::uint64_t hold = behind + (hit ? CoopProjectiles::LandHoldUs(info->kind) : 0);
        const bool landing = r.removed && !explode && now_us - r.got_us < hold;
        if (hit && landing && !r.landed) {
            r.landed = true;
            ++landed_;
            // ai-stuns: it is shown reaching the spot kBehindUs late; a stun there is the thrower's.
            CoopProjectiles::TheShotHits().Add(r.Position(), r.got_us + behind);
            // design-boss-weak-points-0153 phase 2: told at once; our boss judges it (CoopObjects::Sync::JudgeShots).
            if (shot_ends_.size() < CoopWeakPoint::ShotEnds::kKeep) {
                shot_ends_.push_back({it->first, r.player, info->kind, r.Position(), CoopWeakPoint::Unit(r.way)});
            }
        }
        if (hit && landing && r.effect.empty() && hit_effects_ == HitEffectMode::copy &&
            now_us >= r.got_us + behind && !CoopProjectiles::HitEffect(info->kind).empty()) {
            // Issue 166: the copy reaches the spot now (it is shown kBehindUs
            // late): it plays the shootable's own hit effect there, through
            // the game's own emit (the director; once for a copy).
            r.effect = std::string(CoopProjectiles::HitEffect(info->kind));
            // ... and its landing sound on its own sound user, after it.
            r.sound = std::string(CoopProjectiles::HitSound(info->kind));
            r.effect_asked = true;
            ++hit_effects_asked_;
        }
        c.effect = r.effect;
        c.sound = r.sound;
        if (hit && landing && !r.effect_asked && hit_effects_ == HitEffectMode::real &&
            !CoopProjectiles::HitEffect(info->kind).empty()) {
            // The test route: the game's own shootable is made at the spot
            // now and plays its own hit effect when the copy is shown
            // reaching it (kBehindUs late); then it goes.
            r.effect_asked = true;
            ++hit_effects_asked_;
            const std::uint64_t at_us = r.got_us + behind;
            carriers_.push_back({next_key_++, r.actor, r.Position(), std::string(CoopProjectiles::HitEffect(info->kind)),
                                 at_us, at_us + CoopProjectiles::kImpactLifeUs, 0});
            if (carriers_.size() > CoopProjectiles::kMaxImpacts) {  // (never the shot copies' slots)
                carriers_.erase(carriers_.begin(),
                                carriers_.begin() + static_cast<std::ptrdiff_t>(carriers_.size() -
                                                                                CoopProjectiles::kMaxImpacts));
            }
        }
        if (hit && landing && !r.impacted && impacts_on_ && now_us >= r.got_us + behind) {
            // The earlier way (LICHII_COOP_SHOT_IMPACTS=1): impact actors of
            // ours made there. The game never made one (issue 198).
            r.impacted = true;
            for (const std::string_view name : CoopProjectiles::ImpactActors(info->kind)) {
                impacts_.push_back({next_key_++, std::string(name), r.Position(),
                                    now_us + CoopProjectiles::kImpactLifeUs});
                ++impacts_made_;
            }
            // At most kMaxImpacts live: the oldest go (the director deletes
            // them), so sparks never starve the shot copies of slots.
            if (impacts_.size() > CoopProjectiles::kMaxImpacts) {
                impacts_.erase(impacts_.begin(),
                               impacts_.begin() + static_cast<std::ptrdiff_t>(impacts_.size() -
                                                                              CoopProjectiles::kMaxImpacts));
            }
        }
        c.act = explode ? Act::explode : (!r.removed || landing) ? Act::show : Act::remove;
        // Proof line (coop_seen.h, #85): another player's boomerang or hook drawn here, once, when it goes
        // ("drawn 0 ms": it went before a copy was made).
        if (const std::string_view kind = r.actor == "Weapon_Boomerang"     ? "boomerang"
                                          : r.actor == "Shootable_Hook"     ? "hook"
                                          : r.actor == "Shootable_HookLong" ? "longshot"
                                                                            : "";
            !kind.empty() && !r.seen_said) {
            if (made && r.seen_live_us == 0) {
                r.seen_live_us = now_us;
                r.seen_from = c.position;
            }
            if (r.seen_live_us != 0) {
                r.seen_reach = std::max(r.seen_reach, Distance(r.seen_from, c.position));
            }
            if (c.act == Act::remove) {
                r.seen_said = true;
                bomb_notes_.push_back(CoopSeen::Shot(kind, r.player,
                                                     r.seen_live_us != 0 ? (now_us - r.seen_live_us) / 1000 : 0,
                                                     r.seen_reach));
            }
        }
        if (explode && r.explode_once_made && !made) {
            c.act = Act::show;  // made first; blown up once the director has it
        }
        if (explode && !r.blasted) {
            CoopProjectiles::TheBlasts().Add(c.position, now_us);
            r.blasted = true;
        }
        if (c.act == Act::show && CoopBombShare::HiddenWhileHeld(r.actor, c.held, held_chu_stand_in_)) {
            // fix-owner5b-u4: another player's bombchu in their hands is not made here when the pack has no
            // liftless stand-in (fix-owner5c-u6: CoopShot_Bombchu; the game's own one fell through the hands). A
            // live one of an earlier key is deleted (not listed); the let-go's new key (Rekey) makes it there.
            if (!r.hidden_said) {
                r.hidden_said = true;
                bomb_notes_.push_back("bombchu copy " + std::to_string(r.key) + " of P" + std::to_string(r.player) +
                                      (r.held ? ": held by its owner, not made here (made when let go)"
                                              : ": our bowling round runs, not made here"));
            }
            ++it;
            continue;
        }
        if (!made && !r.live && c.act != Act::remove) {  // (made once and gone: the director makes no other of its key)
            NoteAsk(c, now_us);
        }
        copies.push_back(std::move(c));
        ++it;
    }
    // Phase 2: copies made ours; the director lets go of the actor (it is
    // ours now) until it has.
    for (auto it = releasing_.begin(); it != releasing_.end();) {
        const auto live = copies_live.find(it->first);
        if (live == copies_live.end() || live->second == 0 || ++it->second > kReleaseWalks) {
            launches_.erase(it->first);
            it = releasing_.erase(it);
            continue;
        }
        Copy c;
        c.key = it->first;
        c.actor = "Item_Bomb";
        c.act = Act::release;
        if (const auto launch = launches_.find(it->first); launch != launches_.end()) {
            c.launch = launch->second;
        }
        c.place = false;
        copies.push_back(std::move(c));
        ++it;
    }
    // Issue 166: made where they are and left there (no place written); gone
    // from the list, the director deletes them.
    std::erase_if(carriers_, [now_us](const Carrier& c) { return now_us >= c.until_us; });
    for (const Carrier& carrier : carriers_) {
        Copy c;
        c.key = carrier.key;
        c.actor = carrier.actor;
        c.position = carrier.position;
        c.place = false;
        c.real = true;
        if (now_us >= carrier.effect_us) {
            c.effect = carrier.effect;
        }
        copies.push_back(std::move(c));
    }
    std::erase_if(impacts_, [now_us](const Impact& i) { return now_us >= i.until_us; });
    for (const Impact& i : impacts_) {
        Copy c;
        c.key = i.key;
        c.actor = i.actor;
        c.position = i.position;
        c.place = false;
        copies.push_back(std::move(c));
    }
    // Row 343: the other players' casts, made where they are (no place written), the key played once on each.
    ShowFieldCasts(now_us);
    for (const Field& f : fields_) {
        Copy c;
        c.key = f.key;
        c.actor = f.actor;
        c.position = f.position;
        c.place = false;
        c.effect = f.cast;
        copies.push_back(std::move(c));
    }
}

void Sync::CastFields(const std::vector<Seen>& fields) {
    std::map<std::uint64_t, std::string> now;
    for (const Seen& s : fields) {
        const std::string_view key = CastFieldKey(s.name);
        if (key.empty()) {
            continue;
        }
        if (our_fields_.count(s.address) == 0) {
            // New: our Link's cast only when it is made at our Link (its AI keeps it on its maker); one made by
            // anything else in our game is not ours to show at our puppet.
            if (!link_ || !Finite(s.position) || Distance(*link_, s.position) > kFieldAtLinkM) {
                continue;
            }
            CoopLinkSound::NoteOurCastField(std::string(key), false);
        }
        now.emplace(s.address, std::string(key));
        // PvP gap 8: a hit of our cast on a player's _Pvp copy names this actor (sent as a cast strike).
        CoopProjectiles::OwnShots::Shot what;
        what.cast = true;
        CoopProjectiles::TheOwnShots().Note(s.address, CoopEvery::NowUs(), what);
    }
    for (const auto& [address, key] : our_fields_) {
        if (now.count(address) == 0) {
            CoopLinkSound::NoteOurCastField(key, true);
        }
    }
    our_fields_ = std::move(now);
}

void Sync::ShowFieldCasts(std::uint64_t now_us) {
    for (FieldCast& cast : TakeFieldCasts()) {
        const std::string_view actor = CastFieldStandIn(cast.key);
        if (actor.empty() || cast.player == 0) {
            continue;
        }
        // One shown per player and key: a new start (a cast again) or the end takes the old one away.
        std::erase_if(fields_, [&cast](const Field& f) { return f.player == cast.player && f.cast == cast.key; });
        if (cast.end || !Finite(cast.at)) {
            continue;
        }
        fields_.push_back({next_key_++, cast.player, std::move(cast.key), std::string(actor), cast.at,
                           now_us + kFieldLifeUs});
        ++fields_made_;
        if (fields_.size() > kMaxFields) {
            fields_.erase(fields_.begin());  // the oldest goes (the director deletes it)
        }
    }
    std::erase_if(fields_, [now_us](const Field& f) { return now_us >= f.until_us; });
}

std::optional<float> Sync::FuseOf(const Own& m, std::uint64_t now_us) const {
    if (m.taken) {  // phase 2: the fuse handed to us, not our own bombs' clock
        return m.blow_at ? std::optional<float>(CoopBombShare::FuseLeft(*m.blow_at, now_us)) : std::nullopt;
    }
    return fuse_.Left(now_us - m.made_at);
}

std::uint8_t Sync::LookOf(std::uint64_t address, const Own& m) const {
    if (m.rogue_effect) {
        const auto it = made_looks_.find(address);
        return it != made_looks_.end() ? it->second : m.look;
    }
    const auto* info = CoopProjectiles::Find(m.name);
    return info != nullptr ? shot_looks_[static_cast<std::size_t>(info->kind) % shot_looks_.size()] : 0;
}

proto::ObjectState Sync::StateOf(const Own& m, std::uint64_t now_us) const {
    proto::ObjectState out;
    if (m.look != 0) out.shot_look = m.look;  // weapon looks P5
    out.time = {now_us, m.sequence};
    out.position = m.position;
    out.velocity = m.velocity;
    out.rotation = m.rotation;
    if (Explodes(m.name)) {
        out.fuse = FuseOf(m, now_us);
        out.state = m.held ? proto::object_state::held : std::uint8_t{0};
    }
    if (Animated(m.name)) {
        out.animation = m.animation;
    }
    return out;
}

// Phase 2 (coop_bomb_share.h): the bomb share's messages, with the bomb
// share on only.
void Sync::Bombs(std::uint8_t self, std::uint64_t now_us, std::vector<proto::Message>& send) {
    std::vector<proto::Message> inbox;
    {
        std::lock_guard lock(inbox_mutex_);
        inbox.swap(bomb_inbox_);
    }
    const auto own_of = [this](const proto::ObjectId& id) {
        return std::find_if(mine_.begin(), mine_.end(), [&](const auto& e) { return e.second.id == id; });
    };
    for (const auto& message : inbox) {
        if (const auto* ask = std::get_if<proto::HandoverAsk>(&message)) {
            const auto own = own_of(ask->id);
            if (own == mine_.end()) {
                continue;  // not one of our bombs (the objects sync answers the rest)
            }
            const std::string who = "asked for our bomb #" + Hex(ask->id.value) + " by P" +
                                    std::to_string(ask->to_player);
            // Row 332: a bomb flower's fruit is a placed actor of our game: never handed on (never deleted).
            if (auto answer = CoopBombShare::Answer(*ask, own->second.held || own->second.flower,
                                                    StateOf(own->second, now_us))) {
                send.emplace_back(std::move(*answer));
                bomb_notes_.push_back(who + ": handed over");
            } else {
                bomb_notes_.push_back(who + ": kept (our Link holds it)");
            }
        } else if (const auto* handed = std::get_if<proto::HandoverState>(&message)) {
            const bool asked = takes_.Done(handed->id);
            const auto it = copies_.find(handed->id);
            if (it == copies_.end() || !CoopBombShare::IsBomb(it->second.actor) || it->second.removed) {
                if (asked) {
                    bomb_notes_.push_back("bomb #" + Hex(handed->id.value) + " handed to us, but its copy is gone");
                }
                continue;
            }
            it->second.adopt = *handed;
            if (Remote& r = it->second; r.mouth && handed->state.position && Finite(*handed->state.position)) {
                // Its owner's last word on where it flew; and time to reach the mouth (kMouthFuseUs).
                r.track.Add({handed->state.time.server_time_us, *handed->state.position,
                             handed->state.velocity.value_or(Vec3{})});
                r.blow_at = std::max(CoopBombShare::BlowAt(handed->state).value_or(0),
                                     now_us + CoopWeakPoint::kMouthFuseUs);
            }
            it->second.epoch = handed->epoch;
            bomb_notes_.push_back("bomb #" + Hex(handed->id.value) + " handed to us (epoch " +
                                  std::to_string(handed->epoch) + (asked ? ", lifted" : ", its owner left") +
                                  "), fuse " + std::to_string(handed->state.fuse.value_or(-1.0f)));
        } else if (const auto* owner = std::get_if<proto::ObjectOwner>(&message)) {
            if (const auto c = copies_.find(owner->id); c != copies_.end()) {
                c->second.epoch = owner->epoch;
                continue;
            }
            if (owner->owner == self) {
                continue;
            }
            const auto own = own_of(owner->id);
            if (own == mine_.end() || !CoopBombShare::IsBomb(own->second.name) || own->second.flower) {
                continue;
            }
            // Another player has our bomb now: our actor goes without an
            // explosion, and the new owner's samples make the copy here.
            const Own& m = own->second;
            if (m.vtable != 0) {
                doom_.push_back({own->first, m.vtable});
            }
            old_.insert(own->first);
            CoopBombShare::TheOwnBombs().Note(m.id, false);
            proto::ObjectSpawn spawn;
            spawn.player_number = owner->owner;
            spawn.id = m.id;
            spawn.actor = m.name;
            spawn.flags = proto::object_spawn::projectile;
            spawn.state = StateOf(m, now_us);
            // It was lifted: held, until its new owner's first sample. Not when the new owner's puppet is known to
            // stand away from it: their boss took it (coop_weak_point.h), it lies or flies where ours was.
            const auto taker = std::find_if(puppet_places_.begin(), puppet_places_.end(),
                                            [&](const auto& p) { return p.first == owner->owner; });
            const bool lifted = taker == puppet_places_.end() ||
                                !(Distance(taker->second, m.position) > 2.0f * CoopBombShare::kTakeReachM);
            spawn.state.state = lifted ? proto::object_state::held : std::uint8_t{0};
            bomb_notes_.push_back("our bomb #" + Hex(m.id.value) + " is P" + std::to_string(owner->owner) +
                                  "'s now (epoch " + std::to_string(owner->epoch) + ")" +
                                  (m.vtable != 0 ? ": ours deleted" : ": no vtable, ours not deleted"));
            mine_.erase(own);
            std::lock_guard lock(inbox_mutex_);
            inbox_.push_back(std::move(spawn));  // applied on the next Tick
        } else if (const auto* answer = std::get_if<proto::BombAnswer>(&message)) {
            takes_.Done(answer->id);
            if (const auto c = copies_.find(answer->id); c != copies_.end()) {
                c->second.taking = false;
                c->second.refused = true;
                c->second.mouth_refused = c->second.mouth_refused || c->second.mouth;
                c->second.epoch = answer->epoch;
            }
            bomb_notes_.push_back("lift of bomb #" + Hex(answer->id.value) + " refused (" +
                                  std::to_string(static_cast<int>(answer->refusal)) + ")");
        }
    }
    for (const auto& id : takes_.Expired(now_us)) {
        if (const auto c = copies_.find(id); c != copies_.end()) {
            c->second.taking = false;
            c->second.refused = true;
            c->second.mouth_refused = c->second.mouth_refused || c->second.mouth;
        }
        bomb_notes_.push_back("lift of bomb #" + Hex(id.value) + ": no answer, dropped");
    }
    if (auto share = announce_.Due(now_us)) {
        send.emplace_back(*share);
    }
}

// design-boss-weak-points-0153 phase 1: our King Dodongo inhales and another player's bomb, out of their hands and made
// here as the game's own Item_Bomb, is in front of his mouth: BOMB_TAKE, as for a lift, once its flight was seen
// (kFlightSeenUs). It flies on along its thrower's path until it is ours (Adopt), then on its own with that speed, so his own
// inhale can pull it.
void Sync::MouthTakes(std::uint64_t now_us, std::vector<proto::Message>& send) {
    if (!mouth_) {
        return;
    }
    mouth_at_ = now_us;
    for (auto& [id, r] : copies_) {
        if (!CoopBombShare::IsBomb(r.actor) || r.address == 0 || r.held || r.removed || r.taking || r.adopt ||
            r.mouth_refused || r.explode_once_made || r.blasted || r.track.Empty() ||
            (r.track.Last().time_us < r.loose_at + CoopWeakPoint::kFlightSeenUs && now_us < r.loose_at + 500'000) ||
            !CoopWeakPoint::InFront(*mouth_, r.Position())) {
            continue;
        }
        if (auto take = takes_.Lifted(id, r.epoch, now_us)) {
            send.emplace_back(*take);
            r.taking = true;
            r.mouth = true;
            char at[96];
            std::snprintf(at, sizeof at, "%.1f m from him", double(CoopWeakPoint::Apart(mouth_->at, r.Position())));
            bomb_notes_.push_back("P" + std::to_string(r.player) + "'s bomb #" + Hex(id.value) +
                                  " before our inhaling King Dodongo, " + at + ": BOMB_TAKE epoch " +
                                  std::to_string(r.epoch));
        }
    }
}

// Phase 2: a copy the server made ours becomes one of our own once the
// director has the game's own bomb for it (a held stand-in cannot go off:
// the game's own bomb is made first).
void Sync::Adopt(std::uint64_t now_us) {
    for (auto it = copies_.begin(); it != copies_.end();) {
        Remote& r = it->second;
        if (!r.adopt || r.removed) {
            ++it;
            continue;
        }
        if (r.held) {
            Rekey(r, false);
            ++it;
            continue;
        }
        if (r.address == 0 || !r.live) {  // (not on a guess: the director's own word on its actor)
            ++it;
            continue;
        }
        std::optional<Vec3> launch;
        if (r.mouth) {
            // design-boss-weak-points-0153: the copy is shown `behind` late; it is ours once it is shown where its
            // thrower let go of it, so nothing jumps. It was moved by place writes: its body gets the flight's speed.
            const std::uint64_t behind = std::max(CoopProjectiles::Track::kBehindUs, CoopShowDelay::Us(r.player));
            if (now_us < r.track.Last().time_us + behind) {
                ++it;
                continue;
            }
            launch = r.track.EndSpeed(r.loose_at);
            if (!launch) {
                launch = r.track.Last().velocity;
            }
            if (!CoopWeakPoint::FlightSpeed(*launch)) {
                launch.reset();  // it lies still, or no speed a throw has
            }
        }
        Own m;
        m.id = it->first;
        m.name = r.actor;
        m.position = m.sent_position = m.made_position = r.Position();
        m.seen_at = m.made_at = now_us;
        m.sent_at = 0;  // its first sample as ours goes this walk
        m.sequence = r.adopt->state.time.sequence;
        m.rotation = r.rotation;
        m.epoch = r.adopt->epoch;
        m.taken = true;
        m.mouth = r.mouth;
        m.held = m.sent_held = r.taking && !r.mouth;  // (taken for our boss's mouth: in nobody's hands)
        m.blow_at = r.mouth ? r.blow_at : CoopBombShare::BlowAt(r.adopt->state);
        if (!m.blow_at) {
            m.blow_at = r.blow_at;  // the owner's last word on its fuse
        }
        CoopBombShare::TheOwnBombs().Note(m.id, true);
        bomb_notes_.push_back("bomb #" + Hex(m.id.value) + " is ours now" +
                              (m.blow_at ? ", goes off in " +
                                               std::to_string(CoopBombShare::FuseLeft(*m.blow_at, now_us)) + " s"
                                         : std::string(", unlit")) +
                              (launch ? ", flies on at " + std::to_string(Distance(*launch, Vec3{})) + " m/s" : ""));
        if (launch) {
            m.velocity = *launch;
            launches_[r.key] = *launch;
        }
        copy_addresses_.erase(r.address);
        releasing_[r.key] = 0;
        mine_[r.address] = std::move(m);
        it = copies_.erase(it);
    }
}

bool Sync::HasBombchuCopy() const {
    return std::any_of(copies_.begin(), copies_.end(),
                       [](const auto& e) { return CoopBombShare::IsBombchu(e.second.actor); });
}

void Sync::NoteAsk(const Copy& c, std::uint64_t now_us) {
    Ask& ask = asks_[c.key];
    ask.actor = c.actor;
    ask.asked_us = now_us;
    if (!Finite(c.position) || (!ask.places.empty() && Distance(ask.places.back(), c.position) < kAskPlaceStepM)) {
        return;
    }
    if (ask.places.size() >= kAskPlaces) {
        ask.places.erase(ask.places.begin());
    }
    ask.places.push_back(c.position);
}

void Sync::ForgetGuess(std::uint64_t key, Ask& ask) {
    copy_addresses_.erase(ask.address);
    for (auto& [id, r] : copies_) {
        if (r.key == key && r.address == ask.address) {
            r.address = 0;
        }
    }
    ask.address = 0;
}

void Sync::SettleAsks(const std::map<std::uint64_t, std::uint64_t>& copies_live, std::uint64_t now_us) {
    std::set<std::uint64_t> reported;
    for (auto it = asks_.begin(); it != asks_.end();) {
        Ask& ask = it->second;
        if (ask.address != 0 && copy_addresses_.count(ask.address) == 0) {
            ForgetGuess(it->first, ask);  // off the game's list before the director's word: the copy may still come
        }
        const auto live = copies_live.find(it->first);
        const bool made = live != copies_live.end() && live->second != 0;
        if (made) {
            reported.insert(live->second);
        }
        if (made || now_us - ask.asked_us > kAskKeptUs) {
            if (ask.address != 0 && !(made && live->second == ask.address)) {
                ForgetGuess(it->first, ask);  // another actor's: looked at again this walk
            }
            it = asks_.erase(it);
            continue;
        }
        ++it;
    }
    for (auto& [key, ask] : asks_) {
        if (ask.address != 0 && reported.count(ask.address) != 0) {
            ForgetGuess(key, ask);  // it is that copy's
        }
    }
    copy_addresses_.insert(reported.begin(), reported.end());
}

bool Sync::ClaimAsked(const Seen& s) {
    auto best = asks_.end();
    float best_m = kClaimDistance;
    for (auto it = asks_.begin(); it != asks_.end(); ++it) {
        const Ask& ask = it->second;
        if (ask.address != 0 || ask.actor != s.name || ask.places.empty()) {
            continue;
        }
        // Anywhere on the way it was asked for along, and on to its owner's newest place (the director carries it on
        // between two walks).
        std::vector<Vec3> way = ask.places;
        for (const auto& [id, r] : copies_) {
            if (r.key == it->first && !r.track.Empty() && Finite(r.Position())) {
                way.push_back(r.Position());
            }
        }
        float away = Distance(way.front(), s.position);
        for (std::size_t i = 1; i < way.size(); ++i) {
            away = std::min(away, DistanceToLeg(way[i - 1], way[i], s.position));
        }
        if (away < best_m) {
            best = it;
            best_m = away;
        }
    }
    if (best == asks_.end()) {
        return false;
    }
    best->second.address = s.address;
    copy_addresses_.insert(s.address);
    for (auto& [id, r] : copies_) {
        if (r.key == best->first) {
            r.address = s.address;
        }
    }
    return true;
}

void Sync::Rekey(Remote& r, bool held) {
    r.held = held;
    r.key = next_key_++;
    r.hidden_said = false;  // fix-owner5b-u4: said again for the new key
    r.address = 0;
    r.live = false;  // the old actor's going is no blast
}

void Sync::Hands(Own& m, bool first) {
    const auto* info = CoopProjectiles::Find(m.name);
    // fix-owner5b-u4 (owner5b P1 26206: our bombchu in the hands was sent not held, so every other game made it a
    // free shot that fell through the puppet's hands): a bombchu is held as a bomb is (the Lifter's id first).
    const bool held_kind = info != nullptr && (info->kind == CoopProjectiles::Kind::bomb ||
                                               info->kind == CoopProjectiles::Kind::bombchu);
    if (!held_kind || !link_ || !Finite(*link_)) {
        m.held = false;
        m.out_of_hands = 0;
        return;
    }
    Vec3 apart{};
    if (!first) {
        for (int i = 0; i < 3; ++i) {
            apart[i] = m.velocity[i] - link_velocity_[i];
        }
    }
    const float speed_apart =
        std::sqrt(apart[0] * apart[0] + apart[1] * apart[1] + apart[2] * apart[2]);
    const auto said = m.animation ? CoopProjectiles::HeldByAnimation(m.animation->name) : std::nullopt;
    if (said == false) {
        m.held = false;  // its own animation says thrown: at once
        m.out_of_hands = 0;
        return;
    }
    auto lift = CoopBombShare::LifterSays(our_held_, m.actor_id);
    // fix-owner5b-u4-3: only a liftable kind is ever in our Lifter (a bomb). A bombchu is not liftable
    // (docs/native-puppets.md: no Liftable), so the Lifter, read, never holds it: its 'not it' is no word on
    // a bombchu (it let the held chu go after kLeaveHandsWalks, and it fell through the puppet's hands on
    // every other game). For a kind the Lifter cannot hold, only 'holds' counts; else the box and animation.
    if (info->kind != CoopProjectiles::Kind::bomb && lift == CoopBombShare::Lift::not_it) {
        lift = CoopBombShare::Lift::unknown;
    }
    switch (lift) {
    case CoopBombShare::Lift::holds:
        // Row 390: our Link's Lifter holds this bomb's own actor (the game's own word): held, however its
        // place jumps between two reads (rc4 A: 'bombs held' 1/0/1 within one carry, top speed 20 m/s on a
        // put-away; each flip made every other game swap the held stand-in and the bomb copy).
        m.held = true;
        m.out_of_hands = 0;
        return;
    case CoopBombShare::Lift::not_it:
        // The Lifter is read and holds something else or nothing: let go after kLeaveHandsWalks in a row
        // (the game's lift may show it a step after the bomb is made), never by the box.
        if (first) {
            m.held = said == true || CoopProjectiles::InHands(m.position, *link_, speed_apart);
        } else if (m.held && ++m.out_of_hands >= kLeaveHandsWalks) {
            m.held = false;
            m.out_of_hands = 0;
        }
        return;
    case CoopBombShare::Lift::unknown:
        break;  // not read: the box and the animation, as before
    }
    if (said == true || CoopProjectiles::InHands(m.position, *link_, speed_apart)) {
        m.held = true;
        m.out_of_hands = 0;
    } else if (m.held && ++m.out_of_hands >= kLeaveHandsWalks) {
        m.held = false;
        m.out_of_hands = 0;
    }
}

std::size_t Sync::HeldMine() const {
    return std::size_t(std::count_if(mine_.begin(), mine_.end(),
                                     [](const auto& e) { return e.second.held; }));
}

std::size_t Sync::HeldCopies() const {
    return std::size_t(std::count_if(copies_.begin(), copies_.end(), [](const auto& e) {
        return e.second.held && !e.second.removed;
    }));
}

bool Sync::Shot(std::string_view actor, std::uint64_t now_us) {
    Own* newest = nullptr;
    for (auto& [address, m] : mine_) {
        if (m.name == actor && !m.shot_at && (newest == nullptr || m.made_at > newest->made_at)) {
            newest = &m;
        }
    }
    if (newest == nullptr) {
        return false;
    }
    newest->shot_at = now_us;
    newest->shot_from = newest->position;
    return true;
}

Vec3 ShotAxis(const proto::Quat& rotation, int axis) {
    const CoopPuppet::Mat3 m = CoopPuppet::QuatToMatrix(rotation);
    const int column = ((axis % 3) + 3) % 3;
    const float sign = axis >= 3 ? -1.0f : 1.0f;
    return {sign * m[column], sign * m[3 + column], sign * m[6 + column]};
}

void Sync::MakeUpFlight(Own& m, std::uint64_t now_us) {
    if (m.made_up || !m.shot_at || now_us - *m.shot_at < kShotGraceUs ||
        m.shot_top_speed >= kFlySpeed || !m.rotation) {
        return;
    }
    const auto* info = CoopProjectiles::Find(m.name);
    if (info == nullptr) {
        return;
    }
    const float speed = shot_settings_.speed.value_or(CoopProjectiles::ShotSpeed(info->kind));
    const Vec3 dir = ShotAxis(*m.rotation, shot_settings_.axis);
    m.shot_velocity = {dir[0] * speed, dir[1] * speed, dir[2] * speed};
    m.made_up = true;
    made_up_.push_back({m.id, m.name, m.shot_from, m.shot_velocity});
}

Vec3 Sync::ShotPlace(const Own& m, std::uint64_t now_us) const {
    const double t =
        double(std::min<std::uint64_t>(now_us - std::min(now_us, *m.shot_at), kShotFlightUs)) / 1e6;
    return {m.shot_from[0] + float(m.shot_velocity[0] * t),
            m.shot_from[1] + float(m.shot_velocity[1] * t),
            m.shot_from[2] + float(m.shot_velocity[2] * t)};
}

// ---------------------------------------------------------------- Director

void Director::Say(const std::string& text) const {
    if (log_) {
        log_("spawn: " + text);
    }
}

void Director::SetInput(std::uint64_t main_base, std::vector<Copy> copies) {
    std::lock_guard lock(mutex_);
    next_base_ = main_base;
    pose_of_.clear();
    for (const Copy& c : copies) {
        if (c.pose_of != 0) pose_of_[c.key] = c.pose_of;
    }
    next_ = std::move(copies);
    // Row 392: the time these places are for (the present's readings' game frame), as the objects' Mover's wishes.
    next_ms_ = CoopFrameClock::PresentAgeUs() != 0 ? CoopFrameClock::PresentAtMs()
                                                   : CoopFrameClock::SteadyUs() / 1000;
}

void Director::SetEnemies(std::uint64_t main_base, std::vector<Copy> copies) {
    std::lock_guard lock(mutex_);
    next_enemy_base_ = main_base;
    next_enemies_ = std::move(copies);
}

void Director::SetTells(std::uint64_t main_base, std::vector<Tell> tells) {
    std::lock_guard lock(mutex_);
    next_tell_base_ = tells.empty() ? 0 : main_base;
    next_tells_ = std::move(tells);
}

void Director::SetDrops(std::uint64_t main_base, std::vector<Copy> copies) {
    std::lock_guard lock(mutex_);
    next_drop_base_ = main_base;
    next_drops_ = std::move(copies);
}

void Director::SetRides(std::uint64_t main_base, std::vector<Copy> copies) {
    std::lock_guard lock(mutex_);
    next_ride_base_ = main_base;
    next_rides_ = std::move(copies);
}

void Director::SetForms(std::uint64_t main_base, std::vector<Copy> copies) {
    std::lock_guard lock(mutex_);
    next_form_base_ = main_base;
    next_forms_ = std::move(copies);
}

void Director::SetRogue(std::uint64_t main_base, std::vector<Copy> copies) {
    std::lock_guard lock(mutex_);
    next_rogue_base_ = main_base;
    next_rogue_ = std::move(copies);
}

void Director::SetFormCopies(std::uint64_t main_base, std::vector<Copy> copies) {
    std::lock_guard lock(mutex_);
    next_form_copy_base_ = main_base;
    next_form_copies_ = std::move(copies);
}

void Director::SetDoomed(std::vector<Doomed> doomed) {
    if (doomed.empty()) {
        return;
    }
    std::lock_guard lock(mutex_);
    for (Doomed& d : doomed) {
        if (doomed_.size() < 64) {
            d.since_ms = 0;
            doomed_.push_back(d);
        }
    }
}

void Director::SetBlowOwn(const std::vector<Doomed>& blow) {
    if (blow.empty()) {
        return;
    }
    std::lock_guard lock(mutex_);
    for (const Doomed& b : blow) {
        if (blow_own_.size() < 16) {
            blow_own_.push_back(b);
        }
    }
}

std::size_t Director::Deleted() const {
    std::lock_guard lock(mutex_);
    return deleted_;
}

// Enemy shots of copy enemies (coop_enemy_shots.h). Each is checked again
// here, on the calc thread, just before the delete: still on the actor list
// (its node's owner is itself) with the vtable it had, and no copy of ours.
// While one of our creates waits to be taken, nothing is deleted (the
// created actor may already be on the list before it is ours).
std::optional<CoopPuppet::Call> Director::NextDoomed(CoopPuppet::Guest& guest, std::uint64_t now_ms) {
    namespace addr = CoopPuppet::addr;
    constexpr std::uint64_t kNodeOwnerAt = 0x538 + 0x10;  // actor node + its owner
    constexpr std::uint64_t kWaitMs = 1000;
    std::erase_if(done_doomed_, [&](const auto& d) { return now_ms - d.second > 2000; });
    const bool creating = std::any_of(slots_.begin(), slots_.end(), [](const Slot& slot) {
        return slot.key != 0 && slot.phase == Phase::creating;
    });
    std::lock_guard lock(mutex_);
    for (auto it = doomed_.begin(); it != doomed_.end();) {
        Doomed& d = *it;
        if (d.since_ms == 0) {
            d.since_ms = now_ms;
        }
        if (now_ms - d.since_ms > kWaitMs || done_doomed_.count(d.address) != 0) {
            if (done_doomed_.count(d.address) != 0) {
                // build-trial-spots-0144 (fix 5): said, so a dropped delete is seen (a re-used address is erased at
                // its create's take, below: Pending::take).
                Say("enemy shot " + Hex(d.address) + ": delete dropped (deleted " +
                    std::to_string(now_ms - done_doomed_[d.address]) + " ms ago)");
            }
            it = doomed_.erase(it);
            continue;
        }
        if (creating) {
            ++it;
            continue;
        }
        const bool ours =
            std::any_of(slots_.begin(), slots_.end(),
                        [&](const Slot& slot) { return slot.key != 0 && slot.taken == d.address; }) ||
            std::any_of(live_.begin(), live_.end(),
                        [&](const auto& l) { return l.second == d.address; });
        std::uint64_t vtable = 0, owner = 0;
        if (ours || !ReadValue(guest, d.address, vtable) || vtable != d.vtable ||
            !ReadValue(guest, d.address + kNodeOwnerAt, owner) || owner != d.address) {
            it = doomed_.erase(it);
            continue;
        }
        CoopPuppet::Call c;
        c.function = base_ + addr::kRequestDelete;
        c.x[0] = d.address;
        c.x[1] = 0;
        const std::uint64_t address = d.address;
        done_doomed_[address] = now_ms;
        ++deleted_;
        doomed_.erase(it);
        pending_ = Pending::remove;
        pending_slot_ = 0;
        Say("enemy shot " + Hex(address) + " of a copy enemy deleted (the owner's is shown)");
        return c;
    }
    return std::nullopt;
}

std::set<std::uint64_t> Director::RogueAddresses(const std::map<std::uint64_t, std::uint64_t>& live) {
    std::set<std::uint64_t> out;
    for (const auto& [key, actor] : live) {
        if ((key & kRogueKeyBit) != 0 && actor != 0) {
            out.insert(actor);
        }
    }
    return out;
}

std::vector<CoopWeakPoint::MouthBomb> Sync::MouthBombs() const {
    std::vector<CoopWeakPoint::MouthBomb> out;
    for (const auto& [address, m] : mine_) {
        if (m.mouth && !m.blown && !m.held && address != 0) {
            out.push_back({address, static_cast<std::uint64_t>(m.id.value), true});
        }
    }
    for (const auto& [id, r] : copies_) {
        if (r.mouth && (r.taking || r.adopt) && !r.removed && !r.held && !r.blasted && r.address != 0) {
            out.push_back({r.address, static_cast<std::uint64_t>(id.value), false});
        }
    }
    return out;
}

std::set<std::uint64_t> Sync::EffectCopyAddresses() const {
    std::set<std::uint64_t> out;
    for (const auto& [id, r] : copies_) {
        if (r.rogue_effect && r.live && r.address != 0) {
            out.insert(r.address);
        }
    }
    return out;
}

std::map<std::uint64_t, std::uint64_t> Director::Live() const {
    std::lock_guard lock(mutex_);
    return live_;
}

std::size_t Director::UsedCopySlots(bool shots) const {
    return std::size_t(std::count_if(slots_.begin(), slots_.end(), [&](const Slot& s) {
        if (s.key == 0) return false;
        const Lane lane = LaneOf(s.key, s.prop);
        return lane == Lane::enemy || (shots && lane == Lane::shot);
    }));
}

bool Director::LongLivedFull() const {
    return UsedCopySlots(true) >= kCopySlots || UsedCopySlots(false) >= kCopySlots - kShotSlots;
}

std::vector<CoopPose::CopyTarget> Director::PoseTargets() const {
    std::lock_guard lock(mutex_);
    return PoseTargetsOf(pose_of_, live_);
}

std::vector<std::uint64_t> Director::TakeReflected() {
    std::lock_guard lock(mutex_);
    return std::exchange(reflected_, {});
}

std::set<std::uint64_t> Director::LiftedByUs() const {
    std::lock_guard lock(mutex_);
    return lifted_by_us_;
}

bool Director::HeldStandInReady(std::string_view actor) const {
    const std::string_view name = HeldStandIn(actor);
    std::lock_guard lock(mutex_);
    return !name.empty() && stand_ins_.count(std::string(name)) != 0 && no_stand_in_.count(std::string(actor)) == 0;
}

std::set<std::uint64_t> Director::HeldStandInsLive() const {
    std::lock_guard lock(mutex_);
    return held_stand_ins_;
}

std::optional<CoopLiftPlayer::GameHeld> Director::OurHeld() const {
    std::lock_guard lock(mutex_);
    return our_held_;
}

void Sync::SendReflected(const std::vector<std::uint64_t>& keys, std::vector<proto::Message>& send) {
    for (const std::uint64_t key : keys) {
        for (const auto& [id, r] : copies_) {
            if (r.key != key || r.removed) {
                continue;
            }
            proto::Damage d;
            d.id = id;
            d.epoch = r.epoch;
            d.amount = 0;
            d.cause = static_cast<std::uint8_t>(proto::DamageCause::reflected);
            d.position = r.Position();
            send.emplace_back(std::move(d));
            break;
        }
    }
}

// design-copy-giveup-retry-0141 phase 0: the words every create line carries: whether creates are held (and why) and
// whether our Link is in an event (not proven to matter: measured).
static std::string CreateWords(bool in_event) {
    std::string words;
    if (CoopPuppet::CreatesHeld()) {
        words += ", creates held: " + std::string(CoopPuppet::CreatesHeldWhy());
    }
    words += in_event ? ", our Link in an event: yes" : ", our Link in an event: no";
    return words;
}

void Director::Ended(Slot& slot, const std::string& reason, std::string line, bool no_request) {
    slot.reason = reason;
    if (slot.link_gap) {
        line += " (after our Link left the world in the same scene)";
    }
    const std::string key = std::to_string(slot.key);
    if (slot.stand_in || slot.effects || slot.trail || CoopProjectiles::IsImpact(slot.copy_of)) {
        // Their own rules (the done branches of NewFrame): made again as before, or not.
        Say(line);
        slot.phase = Phase::done;
        return;
    }
    if ((slot.key & kFormKeyBit) != 0) {
        // Our own form or spirit fairy: one create per form epoch, as before (its Session's kMakeMs is its clock).
        Say(line + "; own form: not asked again");
        slot.phase = Phase::done;
        return;
    }
    const int retries = slot.tries - 1;
    if (retries >= kCreateRetries) {
        Say(line);
        Say(slot.actor + ": copy " + key + " given up after " + std::to_string(kCreateRetries) +
            " re-asks (last: " + reason + "); asked again after the next scene change");
        given_up_.insert(slot.key);  // the key stays in started_
        slot.phase = Phase::done;
        return;
    }
    slot.retry_after_ms = no_request ? (std::uint64_t{1000} << retries) : kCreateRefusedMs;
    slot.retry_played_ms = 0;
    slot.request = 0;
    slot.phase = Phase::waiting;
    Say(line + "; asked again after " + std::to_string(slot.retry_after_ms / 1000) + " s of play (re-ask " +
        std::to_string(retries + 1) + " of " + std::to_string(kCreateRetries) + ")");
}

Director::Making Director::CreateState(std::uint64_t key) const {
    std::lock_guard lock(mutex_);
    const auto it = making_.find(key);
    return it == making_.end() ? Making::none : it->second;
}

std::map<std::uint64_t, Director::Making> Director::CreateStates() const {
    std::lock_guard lock(mutex_);
    return making_;
}

std::size_t Director::LateFills() const {
    std::lock_guard lock(mutex_);
    return late_fills_;
}

bool Director::Due(const Copy& c, std::uint64_t now_ms) const {
    if (c.act != Act::show || started_.count(c.key) != 0) {
        return false;
    }
    const auto r = remade_.find(c.key);
    if (r == remade_.end()) {
        return true;
    }
    // A copy waiting to be made again: the input in force now decides. A
    // copy killed here is seen gone at once, but Sync sends remakes 0 only
    // after it missed two walks, within the delay.
    return c.remakes != 0 && r->second.count <= c.remakes &&
           now_ms - r->second.gone_ms >= kRemakeDelayMs;
}

const Copy* Director::Wanted(std::uint64_t key) const {
    for (const Copy& c : copies_) {
        if (c.key == key) {
            return &c;
        }
    }
    return nullptr;
}

std::optional<CoopPuppet::Call> Director::Step(CoopPuppet::Guest& guest, bool after_call,
                                               std::uint64_t result, std::uint64_t now_ms) {
    namespace addr = CoopPuppet::addr;
    if (!after_call) {
        NewFrame(guest, now_ms);
    } else if (pending_ == Pending::tell_search || pending_ == Pending::tell_emit) {
        // coop_story_elite.h: no slot is this call's.
        if (telling_ && pending_ == Pending::tell_search) {
            tell_found_ = (result & 1) != 0;
            if (!tell_found_) {
                Say("elite " + Hex(telling_->id) + ": its effect user has no " + telling_->key + "; no tell");
            }
        } else if (telling_) {
            Say("elite " + Hex(telling_->id) + ": wears its tell " + telling_->key + " (the game's own emit)");
        }
        pending_ = Pending::none;
    } else if (pending_ != Pending::none) {
        Slot& slot = slots_[pending_slot_];
        const std::uint64_t handle = SlotBase(pending_slot_) + 0x110;
        switch (pending_) {
        case Pending::malloc:
            allocating_ = false;
            if (result == 0) {
                retry_ms_ = now_ms + 5000;
                Say("malloc gave nothing; again in 5 s");
            } else {
                const std::vector<std::uint8_t> zero(kBlockSize, 0);
                guest.Write(result, zero.data(), zero.size());
                block_ = result;
                Say("block at " + Hex(result));
            }
            break;
        case Pending::launch:
            break;  // the game's own call, no answer; its slot is let go of next
        case Pending::create:
            slot.call_result = result;  // design-copy-giveup-retry-0141 phase 0: the call's answer, for its line
            break;
        case Pending::take:
            WriteValue(guest, handle, std::uint64_t{0});
            if (result == 0 || !ReadValue(guest, result, slot.vtable)) {
                Ended(slot, "the take gave no actor", slot.actor + ": request gave no actor", false);
            } else {
                slot.taken = result;
                slot.phase = Phase::live;
                // build-trial-spots-0144 (fix 5): the game re-used a deleted actor's address for our create: a
                // delete of this new actor is not the old one's again.
                done_doomed_.erase(result);
                if (slot.effects) {
                    effect_fails_[slot.copy_of] = 0;
                }
                if (slot.trail) {
                    trail_fails_[slot.copy_of] = 0;
                }
                if (slot.stand_in || CoopProjectiles::IsImpact(slot.copy_of)) {
                    stand_in_fails_[slot.copy_of] = 0;
                }
                Say(slot.actor + ": copy " + std::to_string(slot.key) + " is actor " + Hex(result));
                if (slot.tries > 1) {
                    Say(slot.actor + ": copy " + std::to_string(slot.key) + " made on try " +
                        std::to_string(slot.tries) + (slot.link_gap ? " (after our Link left the world in the same scene)" : ""));
                } else if (slot.link_gap) {
                    Say(slot.actor + ": copy " + std::to_string(slot.key) +
                        " made after our Link left the world in the same scene (its request lived on)");
                }
                if (on_made_) {
                    on_made_(slot.key);  // (issue 337: the CrawlAnchor live; SetOnMade)
                }
            }
            slot.request = 0;
            break;
        case Pending::drop:
            WriteValue(guest, handle, std::uint64_t{0});
            slot.request = 0;
            Ended(slot, "the game dropped the request", slot.actor + ": request dropped", false);
            break;
        case Pending::search:
            // (the game's search answers a bool: the key is in the user's table)
            emit_found_ = (result & 1) != 0;
            if (emit_look_) {
                if (!emit_found_ && look_notes_ < 8) {
                    ++look_notes_;
                    Say(slot.actor + ": its effect user has no " +
                        std::string(CoopWeaponLook::KeyName(emit_look_key_)) + " (an old pack); copy " +
                        std::to_string(slot.key) + " wears no such look");
                }
                break;
            }
            if (!emit_found_ && emit_notes_ < 8) {
                ++emit_notes_;
                Say(slot.actor + (emit_sound_ ? ": its sound user has no such key; no landing sound for copy "
                                              : ": its effect user has no such key; no hit effect for copy ") +
                    std::to_string(slot.key));
            }
            break;
        case Pending::emit:
            if (emit_look_) {
                if (look_notes_ < 8) {
                    ++look_notes_;
                    Say(slot.actor + ": copy " + std::to_string(slot.key) + " wears its owner's look " +
                        std::string(CoopWeaponLook::KeyName(emit_look_key_)) + " (the game's own emit)");
                }
            } else if (emit_sound_) {
                if (++sounds_done_ <= 8) {
                    Say(slot.actor + ": copy " + std::to_string(slot.key) +
                        " played its landing sound through the game's own emit");
                }
            } else if (++emits_done_ <= 8) {
                Say(slot.actor + ": copy " + std::to_string(slot.key) +
                    " played its hit effect through the game's own emit");
            }
            break;
        default:
            break;
        }
        pending_ = Pending::none;
    }
    if (base_ == 0) {
        return std::nullopt;
    }
    if (std::exchange(emit_found_, false)) {
        if (auto emit = EmitCall(guest, pending_slot_)) {
            return emit;
        }
    }
    if (std::exchange(tell_found_, false)) {
        if (auto emit = TellEmit(guest)) {
            return emit;
        }
    }
    if (auto search = NextEmit(guest)) {
        return search;
    }
    if (auto search = NextTell(guest)) {
        return search;
    }
    if (calls_ < kMaxCallsPerFrame) {
        if (auto call = Next(guest, now_ms)) {
            ++calls_;
            return call;
        }
    }
    if (auto play = NextPlay(guest)) {
        return play;
    }
    return NextSetter(guest);
}

std::string_view StandIn(std::string_view actor) {
    constexpr std::array<std::pair<std::string_view, std::string_view>, 8> kStandIns{{
        {"Shootable_DekuSeed", "CoopShot_Seed"},
        {"NormalArrow", "CoopShot_Arrow"},
        {"Shootable_Hook", "CoopShot_Hook"},
        {"Shootable_HookLong", "CoopShot_HookLong"},
        {"Weapon_Lure", "CoopShot_Lure"},
        {"Weapon_SinkingLure", "CoopShot_SinkingLure"},
        // Issue 85: the game's own boomerang made here homes on our enemies
        // and hits them; the stand-in is its model only.
        {"Weapon_Boomerang", "CoopShot_Boomerang"},
        // Issue 199: another player's Epona under their puppet (coop_ride.h):
        // her model and animations, no AI, physics or riding.
        {"Animal_Epona_Adult", "CoopRide_Epona"},
    }};
    for (const auto& [shared, stand_in] : kStandIns) {
        if (shared == actor) {
            return stand_in;
        }
    }
    return {};
}

bool PoseStandIn(std::string_view actor) {
    return actor == "Shootable_Hook" || actor == "Shootable_HookLong";
}

std::string_view TrailStandIn(std::string_view actor) {
    return actor == "Shootable_DekuSeed" ? std::string_view("CoopShotTrail_Seed") : std::string_view{};
}

std::string_view EffectStandIn(std::string_view actor) {
    if (actor == "Shootable_DekuSeed") {
        return "CoopShotFx_Seed";
    }
    if (actor == "NormalArrow") {
        return "CoopShotFx_Arrow";
    }
    return {};
}

bool StandInOnly(std::string_view actor) {
    // Issue 199: the game's own Epona made here would be a second horse with
    // her own AI (she runs off, or to us): only ever the stand-in.
    return CoopProjectiles::IsLure(actor) || actor == "Animal_Epona_Adult";
}

std::string_view HeldStandIn(std::string_view actor) {
    // fix-owner5c-u6: the bombchu too (CoopShot_Bombchu: its model and animations, no body), so another player's
    // bombchu is seen in their puppet's hands.
    if (actor == "Item_Bomb") return "CoopShot_Bomb";
    if (actor == "Item_Bombchu") return "CoopShot_Bombchu";
    return {};
}

std::string_view CastFieldKey(std::string_view actor) {
    return actor == "ExpandFireField" ? std::string_view("DinFire") : std::string_view{};
}

std::string_view CastFieldStandIn(std::string_view key) {
    return key == "DinFire" ? std::string_view("CoopFx_DinFire") : std::string_view{};
}

namespace {
std::mutex& FieldCastMutex() {
    static std::mutex m;
    return m;
}
std::vector<FieldCast>& FieldCastInbox() {  // under FieldCastMutex
    static std::vector<FieldCast> v;
    return v;
}
} // namespace

void PushFieldCast(FieldCast cast) {
    std::lock_guard lock(FieldCastMutex());
    auto& inbox = FieldCastInbox();
    if (inbox.size() >= 4 * kMaxFields) {
        inbox.erase(inbox.begin());  // (not taken for a while: the oldest go)
    }
    inbox.push_back(std::move(cast));
}

std::vector<FieldCast> TakeFieldCasts() {
    std::lock_guard lock(FieldCastMutex());
    return std::exchange(FieldCastInbox(), {});
}

std::set<std::string> StandInsIn(std::string_view manifest) {
    std::set<std::string> out;
    for (const std::string_view shared :
         {"Shootable_DekuSeed", "NormalArrow", "Shootable_Hook", "Shootable_HookLong", "Weapon_Lure",
          "Weapon_SinkingLure", "Weapon_Boomerang", "Animal_Epona_Adult"}) {
        const std::string quoted = "\"" + std::string(StandIn(shared)) + "\"";
        if (manifest.find(quoted) != std::string_view::npos) {
            out.insert(std::string(StandIn(shared)));
        }
    }
    for (const std::string_view held : {"Item_Bomb", "Item_Bombchu"}) {
        const std::string name(HeldStandIn(held));
        if (manifest.find("\"" + name + "\"") != std::string_view::npos) {
            out.insert(name);
        }
    }
    for (const std::string_view shared : {"Shootable_DekuSeed", "NormalArrow"}) {  // issue 166
        const std::string name(EffectStandIn(shared));
        if (manifest.find("\"" + name + "\"") != std::string_view::npos) {
            out.insert(name);
        }
        const std::string trail(TrailStandIn(shared));  // issue 198 (row 8)
        if (!trail.empty() && manifest.find("\"" + trail + "\"") != std::string_view::npos) {
            out.insert(trail);
        }
    }
    // Row 343: the cast field stand-ins (its "shots").
    for (const std::string_view key : {"DinFire"}) {
        const std::string name(CastFieldStandIn(key));
        if (manifest.find("\"" + name + "\"") != std::string_view::npos) {
            out.insert(name);
        }
    }
    // Issue 166: the impact actors (its "impacts").
    for (const auto kind : {CoopProjectiles::Kind::seed, CoopProjectiles::Kind::arrow}) {
        for (const std::string_view name : CoopProjectiles::ImpactActors(kind)) {
            if (manifest.find("\"" + std::string(name) + "\"") != std::string_view::npos) {
                out.insert(std::string(name));
            }
        }
    }
    return out;
}

void Director::SetStandIns(std::set<std::string> names) {
    std::lock_guard lock(mutex_);
    stand_ins_ = std::move(names);
}

std::optional<CoopPuppet::Call> Director::NextSetter(CoopPuppet::Guest& guest) {
    // The vtable slot ExecuteActorForceSetMtx calls after it writes the
    // place (docs/objects.md): 0x4c6580 for every actor seen so far.
    constexpr std::uint64_t kSetterSlot = 0x218;
    constexpr std::uint64_t kMainSpan = 0x8000000;
    while (!setters_.empty()) {
        const Slot& slot = slots_[setters_.back()];
        setters_.pop_back();
        std::uint64_t vtable = 0, function = 0;
        if (slot.phase != Phase::live || !ReadValue(guest, slot.taken, vtable) ||
            vtable != slot.vtable || !ReadValue(guest, vtable + kSetterSlot, function) ||
            function < base_ || function >= base_ + kMainSpan) {
            continue;
        }
        CoopPuppet::Call c;
        c.function = function;
        c.x[0] = slot.taken;
        c.x[1] = 0;
        return c;
    }
    return std::nullopt;
}

std::optional<CoopPuppet::Call> Director::NextPlay(CoopPuppet::Guest& guest) {
    // The AS controller and slot 0 as the objects' mover reads them
    // (docs/puppet.md "Animation"); the play request for kPlayAs: +0 actor,
    // +8 name, +0x10 slot, +0x14 rate, +0x18 and +0x1c -1.0, +0x20
    // skip-if-same, +0x28 node. The request goes in the slot's create
    // argument (free once the copy is live), the name in its own cell after
    // the slots (kNameCell).
    namespace addr = CoopPuppet::addr;
    constexpr std::size_t kNameMax = kNameCell - 1;
    constexpr float kFrameSlack = 3.0f;
    while (!plays_.empty()) {
        const std::size_t i = plays_.back();
        plays_.pop_back();
        const Slot& slot = slots_[i];
        const Copy* c = Wanted(slot.key);
        if (slot.phase != Phase::live || c == nullptr || !c->animation ||
            c->animation->name.empty() || c->animation->name.size() > kNameMax) {
            continue;
        }
        std::uint64_t at = slot.taken;
        for (const std::uint64_t step : addr::kControllerPath) {
            if (!ReadValue(guest, at + step, at) || at == 0) {
                at = 0;
                break;
            }
        }
        const std::uint64_t controller = at;
        std::int32_t count = 0;
        std::uint64_t array = 0, slot0 = 0, name_at = 0;
        if (controller == 0 || !ReadValue(guest, controller + addr::kSlotCount, count) || count < 1 ||
            !ReadValue(guest, controller + addr::kSlots, array) || array == 0 ||
            !ReadValue(guest, array, slot0) || slot0 == 0) {
            continue;  // no animations (a stand-in without them)
        }
        std::array<char, 64> text{};
        std::string playing;
        if (ReadValue(guest, slot0 + addr::kSlotName, name_at) && name_at != 0 &&
            guest.Read(name_at, text.data(), text.size() - 1)) {
            playing = text.data();
        }
        const auto& want = *c->animation;
        if (playing != want.name) {
            const std::uint64_t b = SlotBase(i);
            auto cell = name_cells_.find(want.name);
            if (cell == name_cells_.end()) {
                if (name_cells_.size() >= kNameCells) {
                    continue;  // every cell taken: not played
                }
                std::array<char, kNameCell> name{};
                std::memcpy(name.data(), want.name.data(), want.name.size());
                const std::size_t index = name_cells_.size();
                if (!guest.Write(block_ + kSlots * kSlotSize + index * kNameCell, name.data(),
                                 name.size())) {
                    continue;
                }
                cell = name_cells_.emplace(want.name, index).first;
            }
            std::array<std::uint8_t, 0x30> request{};
            const float unset = -1.0f;
            const std::uint64_t name_ptr = block_ + kSlots * kSlotSize + cell->second * kNameCell;
            std::memcpy(request.data() + 0x00, &slot.taken, 8);
            std::memcpy(request.data() + 0x08, &name_ptr, 8);
            std::memcpy(request.data() + 0x14, &want.rate, 4);
            std::memcpy(request.data() + 0x18, &unset, 4);
            std::memcpy(request.data() + 0x1c, &unset, 4);
            if (!guest.Write(b, request.data(), request.size())) {
                continue;
            }
            CoopPuppet::Call call;
            call.function = base_ + addr::kPlayAs;
            call.x[0] = b;
            return call;
        }
        float frame = 0.0f;
        if (ReadValue(guest, slot0 + addr::kSlotFrame, frame) && std::isfinite(frame) &&
            std::fabs(frame - want.frame) > kFrameSlack) {
            CoopPuppet::Call call;
            call.function = base_ + addr::kSetAsFrame;
            call.x[0] = controller;
            call.x[1] = 0;  // slot 0
            call.s0 = want.frame;
            return call;
        }
    }
    return std::nullopt;
}

std::uint64_t Director::NameCellOf(CoopPuppet::Guest& guest, const std::string& name) {
    if (name.empty() || name.size() > kNameCell - 1 || block_ == 0) {
        return 0;
    }
    auto cell = name_cells_.find(name);
    if (cell == name_cells_.end()) {
        if (name_cells_.size() >= kNameCells) {
            return 0;  // every cell taken
        }
        std::array<char, kNameCell> text{};
        std::memcpy(text.data(), name.data(), name.size());
        const std::size_t index = name_cells_.size();
        if (!guest.Write(block_ + kSlots * kSlotSize + index * kNameCell, text.data(), text.size())) {
            return 0;
        }
        cell = name_cells_.emplace(name, index).first;
    }
    return block_ + kSlots * kSlotSize + cell->second * kNameCell;
}

// Issue 166. The game's own way to play an effect by its key, as its AI node
// OneShotXLinkSearchAndEmit does (its run is main+0x295b740, read from the
// game's code): the actor's XLink component ([[actor + 0x270] + 0x68]), its
// ELink user (+0x70), then two calls:
//   kXLinkSearch(resource, &locator, key): resource = [[user + 0x58] + 0x18];
//     true when the user's table has the key, and the locator names it;
//   kXLinkEmit(user, &locator, &handle, 0): plays it at the actor (the
//     function itself checks that effects are on and the user may emit).
// The locator (8 bytes) and the handle the emit fills (16 kept for it) live
// in the slot's spare bytes after its name text. The actor is the copy
// itself when it is the EffectStandIn (the default), or the game's own
// shootable made where the copy lands (Copy::real, the test route).
namespace {
constexpr std::uint64_t kComponentXLink = 0x68;
constexpr std::uint64_t kXLinkELinkUser = 0x70;
constexpr std::uint64_t kXLinkSLinkUser = 0x78;  // (CoopPuppetSound: the same search and emit play it)
constexpr std::uint64_t kUserResource = 0x58;
constexpr std::uint64_t kResourceAccessor = 0x18;
constexpr std::uint64_t kXLinkSearch = 0x43db00;
constexpr std::uint64_t kXLinkEmit = 0x440630;
constexpr std::uint64_t kSlotLocator = 0x160;
constexpr std::uint64_t kSlotEmitHandle = 0x168;
static_assert(kSlotEmitHandle + 0x10 <= Director::kSlotSize);
} // namespace

std::uint64_t Director::XLinkUser(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint64_t at) const {
    std::uint64_t table = 0, xlink = 0, user = 0;
    if (actor == 0 || !ReadValue(guest, actor + kActorComponents, table) || table == 0 ||
        !ReadValue(guest, table + kComponentXLink, xlink) || xlink == 0 ||
        !ReadValue(guest, xlink + at, user)) {
        return 0;
    }
    return user;
}

std::uint64_t Director::ELinkUser(CoopPuppet::Guest& guest, std::uint64_t actor) const {
    return XLinkUser(guest, actor, kXLinkELinkUser);
}

std::uint64_t Director::SLinkUser(CoopPuppet::Guest& guest, std::uint64_t actor) const {
    return XLinkUser(guest, actor, kXLinkSLinkUser);
}

std::optional<CoopPuppet::Call> Director::NextEmit(CoopPuppet::Guest& guest) {
    while (!emits_.empty()) {
        const std::size_t i = emits_.back();
        emits_.pop_back();
        Slot& slot = slots_[i];
        const Copy* c = Wanted(slot.key);
        if (slot.phase != Phase::live || c == nullptr) {
            continue;
        }
        // Weapon looks P5: its owner's look keys first (ELink user, each once), then the hit effect (ELink
        // user), then the landing sound (SLink user): each once, whatever comes of it.
        const std::uint8_t looks = static_cast<std::uint8_t>(c->look_keys & ~slot.looked);
        const std::uint8_t look = static_cast<std::uint8_t>(looks & (~looks + 1));
        const bool effect = look == 0 && !slot.emitted && !c->effect.empty();
        const bool sound = look == 0 && !effect && !slot.sounded && !c->sound.empty();
        if (look == 0 && !effect && !sound) {
            continue;
        }
        if (look != 0) {
            slot.looked |= look;
        } else {
            (effect ? slot.emitted : slot.sounded) = true;
        }
        if ((look != 0 && (looks != look || !c->effect.empty() || !c->sound.empty())) ||
            (effect && !slot.sounded && !c->sound.empty())) {
            emits_.push_back(i);  // the rest is asked for when these calls are done
        }
        std::uint64_t vtable = 0, resource = 0, accessor = 0;
        const bool same = ReadValue(guest, slot.taken, vtable) && vtable == slot.vtable;
        const std::uint64_t user =
            !same ? 0 : (look != 0 || effect) ? ELinkUser(guest, slot.taken) : SLinkUser(guest, slot.taken);
        const std::uint64_t key = NameCellOf(guest, look != 0 ? std::string(CoopWeaponLook::KeyName(look))
                                                    : effect  ? c->effect
                                                              : c->sound);
        const std::uint64_t b = SlotBase(i);
        const std::array<std::uint8_t, 0x18> zero{};
        if (user == 0 || key == 0 || !ReadValue(guest, user + kUserResource, resource) || resource == 0 ||
            !ReadValue(guest, resource + kResourceAccessor, accessor) || accessor == 0 ||
            !guest.Write(b + kSlotLocator, zero.data(), zero.size())) {
            if (look != 0) {
                if (look_notes_ < 8) {
                    ++look_notes_;
                    Say(slot.actor + ": copy " + std::to_string(slot.key) +
                        (user == 0 ? " has no effect user; it wears no look (" : " could not ask for its look (") +
                        std::string(CoopWeaponLook::KeyName(look)) + ")");
                }
                continue;
            }
            if (emit_notes_ < 8) {
                ++emit_notes_;
                Say(slot.actor + ": copy " + std::to_string(slot.key) +
                    (effect ? (user == 0 ? " has no effect user; no hit effect" : " could not ask for its hit effect")
                            : (user == 0 ? " has no sound user; no landing sound"
                                         : " could not ask for its landing sound")));
            }
            continue;
        }
        CoopPuppet::Call call;
        call.function = base_ + kXLinkSearch;
        call.x[0] = accessor;
        call.x[1] = b + kSlotLocator;
        call.x[2] = key;
        pending_ = Pending::search;
        pending_slot_ = i;
        emit_sound_ = sound;
        emit_look_ = look != 0;
        emit_look_key_ = look;
        return call;
    }
    return std::nullopt;
}

// coop_story_elite.h: one of the game's own actors' tells, asked once per body, by the same search and emit as a
// copy's effect (in the tells' own bytes after the name cells).
std::optional<CoopPuppet::Call> Director::NextTell(CoopPuppet::Guest& guest) {
    std::erase_if(told_, [&](const auto& t) {
        return std::none_of(tells_.begin(), tells_.end(), [&](const Tell& w) { return w.id == t.first; });
    });
    if (block_ == 0) {
        return std::nullopt;
    }
    for (const Tell& t : tells_) {
        if (const auto it = told_.find(t.id); it != told_.end() && it->second == t.actor) {
            continue;
        }
        std::uint64_t vtable = 0, resource = 0, accessor = 0;
        if (!ReadValue(guest, t.actor, vtable) || vtable != t.vtable) {
            continue;
        }
        const std::uint64_t user = ELinkUser(guest, t.actor);
        const std::uint64_t key = NameCellOf(guest, t.key);
        const std::array<std::uint8_t, 0x18> zero{};
        if (user == 0 || key == 0 || !ReadValue(guest, user + kUserResource, resource) || resource == 0 ||
            !ReadValue(guest, resource + kResourceAccessor, accessor) || accessor == 0 ||
            !guest.Write(TellBase() + kSlotLocator, zero.data(), zero.size())) {
            continue;  // (not ready yet: asked again)
        }
        told_[t.id] = t.actor;
        telling_ = t;
        CoopPuppet::Call call;
        call.function = base_ + kXLinkSearch;
        call.x[0] = accessor;
        call.x[1] = TellBase() + kSlotLocator;
        call.x[2] = key;
        pending_ = Pending::tell_search;
        return call;
    }
    return std::nullopt;
}

std::optional<CoopPuppet::Call> Director::TellEmit(CoopPuppet::Guest& guest) {
    std::uint64_t vtable = 0, locator = 0;
    if (!telling_ || !ReadValue(guest, telling_->actor, vtable) || vtable != telling_->vtable) {
        return std::nullopt;  // (gone between the two calls)
    }
    const std::uint64_t user = ELinkUser(guest, telling_->actor);
    if (user == 0 || !ReadValue(guest, TellBase() + kSlotLocator, locator) || locator == 0) {
        return std::nullopt;
    }
    CoopPuppet::Call call;
    call.function = base_ + kXLinkEmit;
    call.x[0] = user;
    call.x[1] = TellBase() + kSlotLocator;
    call.x[2] = TellBase() + kSlotEmitHandle;
    call.x[3] = 0;
    pending_ = Pending::tell_emit;
    return call;
}

std::optional<CoopPuppet::Call> Director::EmitCall(CoopPuppet::Guest& guest, std::size_t i) {
    const Slot& slot = slots_[i];
    std::uint64_t vtable = 0, locator = 0;
    // (emit_notes_ is the calc thread's, as Say's other callers here)
    if (slot.key == 0 || slot.phase != Phase::live || !ReadValue(guest, slot.taken, vtable) ||
        vtable != slot.vtable) {
        return std::nullopt;  // (gone between the two calls)
    }
    const std::uint64_t user = emit_sound_ ? SLinkUser(guest, slot.taken) : ELinkUser(guest, slot.taken);
    const std::uint64_t b = SlotBase(i);
    if (user == 0 || !ReadValue(guest, b + kSlotLocator, locator) || locator == 0) {
        if (emit_notes_ < 8) {
            ++emit_notes_;
            Say(slot.actor + ": the game's search found the key but named nothing; no " +
                (emit_sound_ ? "landing sound" : "hit effect") + " for copy " + std::to_string(slot.key));
        }
        return std::nullopt;
    }
    CoopPuppet::Call call;
    call.function = base_ + kXLinkEmit;
    call.x[0] = user;
    call.x[1] = b + kSlotLocator;
    call.x[2] = b + kSlotEmitHandle;
    call.x[3] = 0;
    pending_ = Pending::emit;
    pending_slot_ = i;
    return call;
}

void Director::NewFrame(CoopPuppet::Guest& guest, std::uint64_t now_ms) {
    namespace addr = CoopPuppet::addr;
    // Row 622: the play since the last frame. A longer gap (a load, the main thread held) and a frame without our
    // Link (a load, the title) are not play: our game makes no actor then, so no create waits on that time.
    frame_played_ms_ = InWorld() && last_frame_ms_ != 0 && now_ms >= last_frame_ms_ &&
                               now_ms - last_frame_ms_ <= kPlayStepMs
                           ? now_ms - last_frame_ms_
                           : 0;
    last_frame_ms_ = now_ms;
    calls_ = 0;
    setters_.clear();
    plays_.clear();
    emits_.clear();
    emit_found_ = false;
    emit_sound_ = false;
    emit_look_ = false;
    CoopBodyCount::Set(CoopBodyCount::Field::copies,  // row 953: our live copies in the game now
                       static_cast<std::uint64_t>(std::count_if(slots_.begin(), slots_.end(), [](const Slot& s) {
                           return s.key != 0 && s.taken != 0;
                       })));
    {
        // Phase 2 (bomb share): our taken bombs whose handed fuse ran out
        // go off as a copy does (a bomb's life is 1; at 0 the game runs its
        // own explosion), if the actor is still the same one.
        std::vector<Doomed> blow;
        {
            std::lock_guard lock(mutex_);
            blow.swap(blow_own_);
        }
        for (const Doomed& b : blow) {
            std::uint64_t vtable = 0, table = 0, life = 0, value = 0;
            if (ReadValue(guest, b.address, vtable) && vtable == b.vtable &&
                ReadValue(guest, b.address + kActorComponents, table) && table != 0 &&
                ReadValue(guest, table + kComponentLife, life) && life != 0 &&
                ReadValue(guest, life + kLifeValue, value) && value != 0) {
                WriteValue(guest, value + 8, std::int32_t{0});
                // (fix-owner5b-u4: also our bombchu that touched a puppet, Sync's bomb note says which)
                Say("our bomb " + Hex(b.address) + " blown (a taken bomb's handed fuse, or a bombchu at a puppet)");
            } else {
                Say("our bomb " + Hex(b.address) + " not blown: not the same actor any more");
            }
        }
    }
    if (pending_ == Pending::malloc) {
        allocating_ = false;  // the cave did not make the call
    } else if (pending_ == Pending::create) {
        started_.erase(slots_[pending_slot_].key);
        slots_[pending_slot_].key = 0;
    }
    pending_ = Pending::none;
    std::uint64_t base = 0;
    {
        std::lock_guard lock(mutex_);
        base = next_base_ != 0         ? next_base_
               : next_enemy_base_ != 0 ? next_enemy_base_
               : next_drop_base_ != 0  ? next_drop_base_
               : next_ride_base_ != 0  ? next_ride_base_
               : next_form_base_ != 0  ? next_form_base_
               : next_form_copy_base_ != 0 ? next_form_copy_base_
               : next_rogue_base_ != 0     ? next_rogue_base_
                                           : next_tell_base_;
        tells_ = next_tells_;
        copies_ = next_;
        copies_ms_ = next_ms_;
        copies_.insert(copies_.end(), next_enemies_.begin(), next_enemies_.end());
        copies_.insert(copies_.end(), next_drops_.begin(), next_drops_.end());
        copies_.insert(copies_.end(), next_rides_.begin(), next_rides_.end());
        copies_.insert(copies_.end(), next_forms_.begin(), next_forms_.end());
        copies_.insert(copies_.end(), next_form_copies_.begin(), next_form_copies_.end());
        copies_.insert(copies_.end(), next_rogue_.begin(), next_rogue_.end());
    }
    // Row 479 (design-forms-0433 F3): a list emptied with base 0 (the last form, form copy, ride, drop or puppet
    // list gone) is not a new game. While a slot is in use the base is kept, so every live copy goes through the
    // normal delete (Next) and every creating one through the normal drop; once no slot is in use it may go to 0.
    if (base == 0 && base_ != 0 &&
        std::any_of(slots_.begin(), slots_.end(), [](const Slot& slot) { return slot.key != 0; })) {
        base = base_;
    }
    if (base != base_) {
        // A new game (or none): nothing we had is ours any more.
        base_ = base;
        block_ = 0;
        allocating_ = false;
        started_.clear();
        remade_.clear();
        slots_.assign(kSlots, Slot{});
        told_.clear();
        telling_.reset();
        name_cells_.clear();
        effect_fails_.clear();
        no_effects_.clear();
        trail_fails_.clear();
        no_trails_.clear();
        given_up_.clear();
    }
    // design-copy-giveup-retry-0141: the told scene (rule E, in the slot loop) and phase 0's edges.
    {
        std::lock_guard lock(mutex_);
        scene_now_ = scene_;
    }
    const auto being_made = [this] {
        std::size_t n = 0;
        std::string names;
        for (const Slot& s : slots_) {
            if (s.key != 0 && (s.phase == Phase::creating || s.phase == Phase::waiting)) {
                names += (n++ == 0 ? "" : ", ") + s.actor;
            }
        }
        return std::pair{n, names};
    };
    bool scene_changed = false;
    if (!scene_now_.empty()) {
        if (!last_scene_.empty() && scene_now_ != last_scene_) {
            scene_changed = true;
        } else if (scene_went_empty_) {
            if (const auto [n, names] = being_made(); n != 0) {
                Say("the scene went unknown and came back as " + scene_now_ + " while " + std::to_string(n) +
                    " copies were being made (" + names + "): no scene change, their requests are waited on");
            }
        }
        last_scene_ = scene_now_;
        scene_went_empty_ = false;
    } else if (!last_scene_.empty()) {
        scene_went_empty_ = true;
    }
    const bool in_world = InWorld();
    if (was_in_world_ && !in_world) {
        if (const auto [n, names] = being_made(); n != 0) {
            // Not a load signal (a Link read can fail inside one scene): waited on, never ended here.
            Say("our Link left the world in " + (last_scene_.empty() ? std::string("an unknown scene") : last_scene_) +
                " while " + std::to_string(n) + " copies were being made (" + names +
                "): waited on, not ended (only a scene change ends a request)");
            for (Slot& s : slots_) {
                if (s.key != 0 && (s.phase == Phase::creating || s.phase == Phase::waiting)) {
                    s.link_gap = true;
                }
            }
        }
    }
    was_in_world_ = in_world;
    const bool held = CoopPuppet::CreatesHeld();
    const bool held_ended = held_last_ && !held;
    held_last_ = held;
    if ((scene_changed || held_ended) && !given_up_.empty()) {
        for (const std::uint64_t key : given_up_) {
            started_.erase(key);
        }
        Say(std::to_string(given_up_.size()) + " given-up copies asked again (" +
            (scene_changed ? "the scene changed to " + scene_now_ : std::string("creates are no longer held")) + ")");
        given_up_.clear();
    }
    std::erase_if(remade_, [this](const auto& e) { return Wanted(e.first) == nullptr; });
    // fix-hv-combat-0152: another player's form keeps one key for the whole form, but its copy goes and is wanted again
    // under it (they were not heard for a while, PvP switched, they fell and stood up). Kept as started, it was never
    // made again: no body to strike, their game dropping our geometric hits. Not wanted and out of its slot: forgotten.
    // One that went by itself while wanted, or was given up, stays as it was.
    std::erase_if(started_, [this](std::uint64_t key) {
        return (key & kFormCopyKeyBit) != 0 && (key >> 59) == 0 && Wanted(key) == nullptr &&
               given_up_.count(key) == 0 &&
               std::none_of(slots_.begin(), slots_.end(), [key](const Slot& s) { return s.key == key; });
    });
    for (const Copy& c : copies_) {  // A336 (Copy::forget): out of its slot, whichever way it went
        if (c.forget && c.act == Act::remove &&
            std::none_of(slots_.begin(), slots_.end(), [&c](const Slot& s) { return s.key == c.key; })) {
            started_.erase(c.key);
            remade_.erase(c.key);
            given_up_.erase(c.key);
        }
    }
    // Row 392: followed copies (Copy::velocity) no longer wanted or followed: they start again when they are.
    std::erase_if(follow_, [this](const auto& f) {
        const Copy* c = Wanted(f.first);
        return c == nullptr || !c->velocity;
    });
    frame_ms_ = cadence_.At(now_ms);  // jitter-2: the game frames' time made even
    std::map<std::uint64_t, std::uint64_t> live;
    // bomb-putaway-0131: what our Link's Lifter holds this frame (its state and the held actor's id, as row 312
    // reads it: CoopLiftPlayer namespace held), read once; a bomb copy whose own id it is, is our lift.
    std::optional<CoopLiftPlayer::GameHeld> our_held;
    if (const std::uint64_t link = our_link_.load(std::memory_order_relaxed); link != 0) {
        std::uint64_t table = 0, lifter = 0;
        CoopLiftPlayer::GameHeld g;
        if (ReadValue(guest, link + kActorComponents, table) && table != 0 &&
            ReadValue(guest, table + CoopLiftPlayer::held::kComponentLifter, lifter) && lifter != 0 &&
            ReadValue(guest, lifter + CoopLiftPlayer::held::kLifterState, g.state) &&
            ReadValue(guest, lifter + CoopLiftPlayer::held::kLifterHeldId, g.id)) {
            our_held = g;
        }
    }
    std::set<std::uint64_t> lifted_by_us;
    // Row 414 step 2: the copies a holder's real Player's Lifter holds (as last read): no place of ours on them.
    const auto natively = CoopPuppet::NativelyHeldObjects();
    std::array<std::uint64_t, CoopLiftPlayer::object_hold::kPlayers> bomb_holders{};
    // Row 501 F3: every held bomb copy in a holder's hands (stand-in too, F3a), whether last frame's candidate is
    // still one (F3b), and the copies live as their held stand-in (F3 a2).
    std::array<std::uint64_t, CoopLiftPlayer::object_hold::kPlayers> bombs_in_hands{};
    std::array<bool, CoopLiftPlayer::object_hold::kPlayers> candidate_still{};
    std::set<std::uint64_t> held_stand_ins;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        Slot& slot = slots_[i];
        if (slot.key == 0) {
            continue;
        }
        const std::uint64_t handle = SlotBase(i) + 0x110;
        if (slot.phase == Phase::creating || slot.phase == Phase::waiting) {
            // design-copy-giveup-retry-0141 rule E (CoopPuppet's CreateEndedByLoad): only a told scene, not empty and
            // other than the one the create was asked in, ends it. Our Link gone or an empty scene is no load.
            if (slot.scene.empty()) {
                slot.scene = scene_now_;  // asked while the scene was not known: the first scene told is its own
            } else if (!scene_now_.empty() && scene_now_ != slot.scene) {
                WriteValue(guest, handle, std::uint64_t{0});  // the load ended its request: never read again
                const bool own_form = (slot.key & kFormKeyBit) != 0;
                Say(slot.actor + ": copy " + std::to_string(slot.key) + ": asked in " + slot.scene +
                    ", not made before the scene changed to " + scene_now_ + ": the load ends its request; " +
                    (own_form ? "own form: not asked again" : "asked again here"));
                if (!own_form) {
                    started_.erase(slot.key);  // a fresh want in the new scene (not a try)
                }
                slot = Slot{};
                continue;
            }
        }
        if (slot.phase == Phase::creating) {
            ++slot.frames;
            std::uint64_t request = 0;
            std::uint32_t word = 0;
            const bool filled = slot.request == 0 && ReadValue(guest, handle, request) && request != 0;
            if (filled && !slot.cell_seen) {
                slot.cell_seen = true;
                if (slot.frames > 1) {
                    std::size_t n = 0;
                    {
                        std::lock_guard lock(mutex_);
                        n = ++late_fills_;
                    }
                    if (n <= 8) {
                        Say(slot.actor + ": copy " + std::to_string(slot.key) + ": its request was first seen " +
                            std::to_string(slot.frames) + " frames after the create call (" + std::to_string(n) +
                            " late so far)");
                    }
                }
            }
            if (filled && ReadValue(guest, request, word)) {
                const std::uint32_t state = word & 0xffff;
                if (state == addr::kRequestReady || state == addr::kRequestDrop) {
                    slot.request = request;
                } else if (state == 5 || state == 6) {
                    WriteValue(guest, handle, std::uint64_t{0});
                    Ended(slot, "refused, state " + std::to_string(state),
                          slot.actor + ": create failed (the game's request state " + std::to_string(state) +
                              ", not ready or dropped: refused here" + CreateWords(in_event_.load()) + ")",
                          false);
                } else {
                    slot.loading_state = int(state);
                }
            }
            if (slot.phase == Phase::creating && slot.request == 0) {
                slot.played_ms += frame_played_ms_;
            }
            if (slot.phase == Phase::creating && slot.request == 0 && slot.played_ms > kCreateTimeoutMs) {
                if (filled) {
                    // Case A: the game is still working on it (state 0-2): the request IS the copy; no second create.
                    if (slot.played_ms >= slot.loading_said_ms) {
                        Say(slot.actor + ": copy " + std::to_string(slot.key) + " still loading after " +
                            std::to_string(slot.played_ms / 1000) + " s of play (request state " +
                            (slot.loading_state < 0 ? std::string("unread") : std::to_string(slot.loading_state)) +
                            CreateWords(in_event_.load()) + "): waited on, no second create");
                        slot.loading_said_ms = slot.played_ms + kLoadingSayMs;
                    }
                } else {
                    // Case B: the create call made no request.
                    Ended(slot, "no request",
                          slot.actor + ": create timed out (no request after " +
                              std::to_string(kCreateTimeoutMs / 1000) + " s of play): copy " +
                              std::to_string(slot.key) + ": the create made no request (call returned " +
                              Hex(slot.call_result) + CreateWords(in_event_.load()) + ")",
                          true);
                }
            }
        } else if (slot.phase == Phase::waiting) {
            const Copy* c = Wanted(slot.key);
            std::uint64_t request = 0;
            if (c == nullptr || c->act != Act::show) {
                Say(slot.actor + ": copy " + std::to_string(slot.key) + " no longer wanted; not asked again");
                slot = Slot{};  // its key stays in started_
                continue;
            }
            if (ReadValue(guest, handle, request) && request != 0) {
                // A request that came after its wait (case B's residue): it is the copy, no second create.
                Say(slot.actor + ": copy " + std::to_string(slot.key) +
                    ": its request came after all; taken as the copy (no second create)");
                slot.phase = Phase::creating;
                slot.played_ms = 0;
                slot.cell_seen = true;
                slot.loading_said_ms = 0;
            } else {
                slot.retry_played_ms += frame_played_ms_;
            }
        } else if (slot.phase == Phase::live) {
            std::uint64_t vtable = 0;
            std::uint32_t state = 0;
            if (!ReadValue(guest, slot.taken, vtable) || vtable != slot.vtable ||
                !ReadValue(guest, slot.taken + addr::kActorState, state) || Gone(state)) {
                slot.phase = Phase::done;  // it went by itself (a fuse, a hit)
                if (const Copy* c = Wanted(slot.key);
                    c != nullptr && c->act == Act::show && c->remakes != 0) {
                    Remade& r = remade_[slot.key];
                    if (r.count < c->remakes) {
                        ++r.count;
                        r.gone_ms = now_ms;
                        started_.erase(slot.key);
                        Say(slot.actor + ": copy " + std::to_string(slot.key) +
                            " went by itself; made again (" + std::to_string(r.count) + " of " +
                            std::to_string(c->remakes) + ")");
                    } else {
                        Say(slot.actor + ": copy " + std::to_string(slot.key) +
                            " went by itself; not made again (made " + std::to_string(r.count) +
                            " times already)");
                    }
                }
            } else if (const Copy* c = Wanted(slot.key);
                       c != nullptr && c->act != Act::remove && c->place &&
                       !CoopLiftPlayer::object_hold::Skip(slot.taken, natively) &&
                       !(c->yields_to_lift && c->act == Act::show &&
                         (OurLifterHolds(guest, our_held, slot, lifted_by_us) ||
                          CoopProjectiles::HeldByAnimation(PlayingName(guest, slot.taken)).value_or(false)))) {
                // Row 308: a bomb copy our Link is lifting (our Link's Lifter holds it, bomb-putaway-0131; or its
                // slot 0 plays Lifted) is not put back at the owner's place nor given the owner's animation: the
                // game's lift goes on and the walk sends the take.
                // Row 392: a followed copy (a shot or bomb in flight, a held bomb) is drawn in even steps each game
                // frame, as jitter-b's copies (coop_follow.h); a gap past kJumpM (made, a bounce) is taken at once.
                Vec3 at = c->position;
                if (c->velocity) {
                    const CoopFollow::Vec3 drawn = follow_[slot.key].Step(
                        {at[0], at[1], at[2]}, {(*c->velocity)[0], (*c->velocity)[1], (*c->velocity)[2]},
                        copies_ms_, frame_ms_);
                    at = {drawn[0], drawn[1], drawn[2]};
                }
                if (c->rotation) {
                    // Place and turn are one block at +0x31c, as the Mover writes them.
                    std::array<float, 12> transform{};
                    std::memcpy(transform.data(), at.data(), 12);
                    std::memcpy(transform.data() + 3, c->rotation->data(), 36);
                    guest.Write(slot.taken + addr::kActorPosition, transform.data(), 48);
                } else {
                    WriteValue(guest, slot.taken + addr::kActorPosition, at);
                }
                if (slot.stand_in || Bodyless(guest, slot.taken)) {
                    // No physics to hand the place to: the engine's pending
                    // transform too, as the puppet is placed (CoopPuppet::Director::Pose).
                    // downed-move-0130-2: also the game's own actor with no body (the downed child's
                    // CrawlAnchor): with the place alone its calc put it back where it was made each frame,
                    // and the attention's fan (r 1.5 m, from 0 to 1.5 m above it) lost our Link as he slid.
                    WriteValue(guest, slot.taken + addr::kActorPositionRequest, at);
                    if (c->rotation) {
                        WriteValue(guest, slot.taken + addr::kActorRotationRequest, *c->rotation);
                    }
                }
                if (c->setter && c->act == Act::show && !slot.stand_in) {
                    setters_.push_back(i);
                }
                if (c->act == Act::show && !slot.stand_in && !slot.reflected) {
                    // Row 177: our Link's sword or shield on another player's shot here, as the game's own
                    // hit lists of the copy hold it; the owner's game sends its real shot back.
                    const std::string& shared = slot.copy_of.empty() ? slot.actor : slot.copy_of;
                    const auto way = CoopShotReflect::ReflectedBy(shared);
                    if (way != CoopShotReflect::Way::none && slot.hits_noted < 3) {
                        if (const std::string hits = CoopShotReflect::Describe(guest, slot.taken); !hits.empty()) {
                            ++slot.hits_noted;
                            Say(shared + ": copy " + std::to_string(slot.key) + " hit lists (our Link " +
                                Hex(our_link_.load(std::memory_order_relaxed)) + "):" + hits);
                        }
                    }
                    if (way != CoopShotReflect::Way::none &&
                        CoopShotReflect::OurHit(guest, slot.taken, our_link_.load(std::memory_order_relaxed), way)) {
                        slot.reflected = true;
                        {
                            std::lock_guard lock(mutex_);
                            if (reflected_.size() < 64) {
                                reflected_.push_back(slot.key);
                            }
                        }
                        Say(shared + ": copy " + std::to_string(slot.key) + " sent back by our Link (" +
                            CoopShotReflect::NameOf(way) + "): told its owner");
                    }
                }
                // anim-sync-all P1: a copy its player's poses drive (CoopPose::WriteCopies: their horse) plays no AS
                // command, as a puppet under its pose (puppet.md "Pose"); when they stop, the command again.
                if (c->animation && c->act == Act::show && !c->animation->name.empty() &&
                    !CoopPose::DrivesCopyActor(slot.taken, now_ms)) {
                    plays_.push_back(i);  // issue 169: the fuse's blink
                }
                if (c->act == Act::explode && !slot.exploded) {
                    // A bomb's life is 1; at 0 the game runs its own explosion.
                    std::uint64_t table = 0, life = 0, value = 0;
                    if (ReadValue(guest, slot.taken + kActorComponents, table) && table != 0 &&
                        ReadValue(guest, table + kComponentLife, life) && life != 0 &&
                        ReadValue(guest, life + kLifeValue, value) && value != 0) {
                        WriteValue(guest, value + 8, std::int32_t{0});
                        Say(slot.actor + ": copy " + std::to_string(slot.key) + " exploded");
                    }
                    slot.exploded = true;
                    slot.since_ms = now_ms;
                }
                if (slot.exploded && now_ms - slot.since_ms > 3000) {
                    slot.phase = Phase::done;  // it should be gone by now; let go
                }
            }
        }
        if (slot.phase == Phase::live) {
            // Issue 166: the hit effect and the landing sound, once each (also for an actor that is
            // not placed: Copy::real); weapon looks P5: its owner's look keys, once each.
            if (const Copy* c = Wanted(slot.key);
                c != nullptr && c->act == Act::show &&
                ((!slot.emitted && !c->effect.empty()) || (!slot.sounded && !c->sound.empty()) ||
                 (c->look_keys & ~slot.looked) != 0)) {
                emits_.push_back(i);
            }
        }
        if (slot.phase == Phase::done) {
            if (slot.trail && slot.taken == 0) {
                // Issue 198 (row 8): the seed copy with its trail never became
                // an actor: made again, and after kStandInTries in a row as the
                // EffectStandIn (the copy as before row 8: no trail).
                started_.erase(slot.key);
                if (++trail_fails_[slot.copy_of] >= kStandInTries &&
                    no_trails_.insert(slot.copy_of).second) {
                    Say(slot.copy_of + ": " + slot.actor + " could not be made " +
                        std::to_string(kStandInTries) +
                        " times in a row; the copy without a trail is used (no seed trail this session)");
                }
            } else if (slot.effects && slot.taken == 0) {
                // Issue 166: the stand-in with the shootable's effect users
                // never became an actor: made again, and after kStandInTries
                // in a row as the plain stand-in (seen, with no hit effect).
                started_.erase(slot.key);
                if (++effect_fails_[slot.copy_of] >= kStandInTries &&
                    no_effects_.insert(slot.copy_of).second) {
                    Say(slot.copy_of + ": " + slot.actor + " could not be made " +
                        std::to_string(kStandInTries) +
                        " times in a row; the plain stand-in is used (no hit effect this session)");
                }
            } else if (slot.stand_in && slot.taken == 0) {
                // A stand-in that never became an actor (create failed,
                // timed out or dropped, or the take gave none): the copy is
                // made again; after kStandInTries in a row, as the game's
                // own actor for the rest of the session.
                started_.erase(slot.key);
                if (++stand_in_fails_[slot.copy_of] >= kStandInTries) {
                    std::lock_guard lock(mutex_);  // Next reads it under the lock
                    if (no_stand_in_.insert(slot.copy_of).second) {
                        Say(slot.copy_of + ": " + slot.actor + " could not be made " +
                            std::to_string(kStandInTries) + " times in a row; the game's own actor is used");
                    }
                }
            } else if (slot.taken == 0 && CoopProjectiles::IsImpact(slot.copy_of)) {
                // An impact actor the game will not make (issue 198: dropped every
                // time so far): after kStandInTries in a row, none for the session.
                if (++stand_in_fails_[slot.copy_of] >= kStandInTries) {
                    std::lock_guard lock(mutex_);
                    if (no_stand_in_.insert(slot.copy_of).second) {
                        Say(slot.copy_of + ": could not be made " + std::to_string(kStandInTries) +
                            " times in a row; no more of it this session (rebuild the puppet pack)");
                    }
                }
            }
            slot = Slot{};
            continue;
        }
        if (slot.phase == Phase::live) {
            live[slot.key] = slot.taken;
            if (const Copy* c = Wanted(slot.key); c != nullptr && CoopBombShare::IsBomb(c->actor)) {
                // Also once taken (place off): the walk keeps seeing the lift until the hand-over.
                OurLifterHolds(guest, our_held, slot, lifted_by_us);
                // Row 414 step 2: the game's own bomb in another player's hands: that player's real Player's
                // Lifter holds it (ObjectHoldCall), as the cucco or a pot; not while our Link takes it.
                // Row 501 F3b: the FIRST held bomb of a holder is offered (not the last), and last frame's candidate
                // stays while it is still one (object_hold::KeepCandidate, after the loop).
                // Row 501 F3a (review-0140-o R3: the same gates as the candidate, so our Link's own lift of it,
                // yields_to_lift, never forces the holder's real Player): any held copy, the stand-in too.
                if (c->act == Act::show && !c->yields_to_lift && slot.copy_of == "Item_Bomb" &&
                    c->holder < bomb_holders.size() && c->held && slot.taken != 0) {
                    if (bombs_in_hands[c->holder] == 0) bombs_in_hands[c->holder] = slot.taken;
                    if (slot.stand_in) held_stand_ins.insert(slot.key);
                    if (CoopLiftPlayer::object_hold::BombCandidate(c->held, slot.taken != 0, slot.stand_in)) {
                        if (bomb_holders[c->holder] == 0) bomb_holders[c->holder] = slot.taken;
                        if (slot.taken == bomb_candidate_[c->holder]) candidate_still[c->holder] = true;
                    }
                }
            }
        }
    }
    for (std::size_t h = 0; h < bomb_holders.size(); ++h) {
        bomb_holders[h] = CoopLiftPlayer::object_hold::KeepCandidate(bomb_candidate_[h], candidate_still[h],
                                                                     bomb_holders[h]);
    }
    bomb_candidate_ = bomb_holders;
    CoopPuppet::SetBombHolders(bomb_holders, bombs_in_hands);
    for (const std::uint64_t key : lifted_by_us) {
        if (lifted_said_.count(key) == 0) {
            Say("bomb copy " + std::to_string(key) + ": our Link's Lifter holds it (the game's lift: the take)");
        }
    }
    lifted_said_ = lifted_by_us;
    // design-copy-giveup-retry-0141: where each key's create is, for the consumers (CreateState).
    std::map<std::uint64_t, Making> making;
    for (const Slot& s : slots_) {
        if (s.key != 0) {
            making[s.key] = s.phase == Phase::creating ? (s.cell_seen ? Making::loading : Making::asking)
                            : s.phase == Phase::waiting ? Making::retrying
                            : s.phase == Phase::live    ? Making::live
                                                        : Making::none;
        }
    }
    for (const std::uint64_t key : given_up_) {
        making[key] = Making::given_up;
    }
    // fix-hv-spirit-415-0141 (issue 415: a spirit's fairy copy given up while it waited for a slot): wanted and due
    // with no slot yet is queued, so a consumer's own make clock (CoopFormCopies::Copies::kMakeMs) waits for it.
    for (const Copy& c : copies_) {
        if (making.count(c.key) == 0 && Due(c, now_ms)) {
            making[c.key] = Making::queued;
        }
    }
    enemy_slots_full_.store(LongLivedFull(), std::memory_order_relaxed);
    std::lock_guard lock(mutex_);
    making_ = std::move(making);
    live_ = std::move(live);
    held_stand_ins_ = std::move(held_stand_ins);
    lifted_by_us_ = std::move(lifted_by_us);
    our_held_ = our_held;  // row 390
}

// bomb-putaway-0131: our Link's Lifter (`held`, read this frame) holds this bomb copy's own actor: its id
// (+0x458, CoopLiftPlayer::held::kActorId) is the Lifter's held id (CoopLiftPlayer::HeldOf this_copy). Noted in
// `lifted` (the walk's take); not a stand-in (the held stand-in is the owner's hold).
bool Director::OurLifterHolds(CoopPuppet::Guest& guest, const std::optional<CoopLiftPlayer::GameHeld>& held,
                              const Slot& slot, std::set<std::uint64_t>& lifted) const {
    if (!held || slot.stand_in || slot.taken == 0 || slot.phase != Phase::live) {
        return false;
    }
    std::uint32_t id = CoopLiftPlayer::held::kNoId;
    if (!ReadValue(guest, slot.taken + CoopLiftPlayer::held::kActorId, id) ||
        CoopLiftPlayer::HeldOf(*held, id) != CoopLiftPlayer::HeldBy::this_copy) {
        return false;
    }
    lifted.insert(slot.key);
    return true;
}

std::optional<CoopPuppet::Call> Director::LaunchCall(CoopPuppet::Guest& guest, std::size_t i, const Vec3& speed) {
    namespace rb = CoopLiftPlayer::rigid_body_velocity;
    const Slot& slot = slots_[i];
    std::uint64_t vtable = 0, body = slot.taken, body_vtable = 0;
    if (!ReadValue(guest, slot.taken, vtable) || vtable != slot.vtable) {
        return std::nullopt;
    }
    for (const std::uint64_t offset : rb::kChain) {
        if (body == 0 || !ReadValue(guest, body + offset, body)) {
            body = 0;
        }
    }
    if (body != 0) {
        ReadValue(guest, body, body_vtable);
    }
    // The slot's create argument is free once the copy is live (NextPlay).
    const std::array<float, 4> words{speed[0], speed[1], speed[2], 0.0f};
    if (!CoopLiftPlayer::RigidBodyStillOk(true, base_, body, body_vtable) ||
        !guest.Write(SlotBase(i), words.data(), sizeof words)) {
        Say(slot.actor + ": copy " + std::to_string(slot.key) + " let go with no speed: its rigid body was not read");
        return std::nullopt;
    }
    CoopPuppet::Call c;
    c.function = base_ + rb::kSetNextLinearVelocity;
    c.x[0] = body;
    c.x[1] = SlotBase(i);
    c.x[2] = 0;
    char text[80];
    std::snprintf(text, sizeof text, " let go at %.1f %.1f %.1f m/s", double(speed[0]), double(speed[1]),
                  double(speed[2]));
    Say(slot.actor + ": copy " + std::to_string(slot.key) + text);
    return c;
}

std::optional<CoopPuppet::Call> Director::Next(CoopPuppet::Guest& guest, std::uint64_t now_ms) {
    namespace addr = CoopPuppet::addr;
    if (auto doomed = NextDoomed(guest, now_ms)) {
        return doomed;
    }
    const bool any_new = std::any_of(copies_.begin(), copies_.end(), [&](const Copy& c) {
        return Due(c, now_ms);
    });
    if (block_ == 0) {
        if ((!any_new && tells_.empty()) || allocating_ || now_ms < retry_ms_) {
            return std::nullopt;
        }
        CoopPuppet::Call c;
        c.function = base_ + addr::kMalloc;
        c.x[0] = kBlockSize;
        allocating_ = true;
        pending_ = Pending::malloc;
        return c;
    }
    // Takes, drops and deletes first.
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        Slot& slot = slots_[i];
        if (slot.key == 0) {
            continue;
        }
        if (slot.phase == Phase::creating && slot.request != 0) {
            std::uint32_t word = 0;
            ReadValue(guest, slot.request, word);
            CoopPuppet::Call c;
            c.x[0] = slot.request;
            if ((word & 0xffff) == addr::kRequestReady) {
                c.function = base_ + addr::kTakeCreated;
                c.x[1] = 1;
                pending_ = Pending::take;
            } else {
                c.function = base_ + addr::kDropCreate;
                pending_ = Pending::drop;
            }
            pending_slot_ = i;
            return c;
        }
        if (slot.phase == Phase::live) {
            const Copy* want = Wanted(slot.key);
            if (want != nullptr && want->act == Act::release) {
                if (want->launch && !slot.launched) {
                    slot.launched = true;
                    if (auto launch = LaunchCall(guest, i, *want->launch)) {
                        pending_ = Pending::launch;
                        pending_slot_ = i;
                        return launch;
                    }
                }
                // Its maker has the actor now: the slot is free, the actor stays.
                {
                    std::lock_guard lock(mutex_);
                    live_.erase(slot.key);
                }
                slot = Slot{};
                continue;
            }
            if (want == nullptr || want->act == Act::remove) {
                // Row 414 step 2: a holder's Lifter still holds it: that Lifter lets go first (the game's own drop,
                // ObjectHoldCall, now that it is no longer a candidate), then it is deleted.
                if (slot.let_go_since_ms == 0) {
                    slot.let_go_since_ms = now_ms;
                }
                if (CoopLiftPlayer::object_hold::DeleteWaits(
                        CoopLiftPlayer::object_hold::Skip(slot.taken, CoopPuppet::NativelyHeldObjects()),
                        now_ms - slot.let_go_since_ms)) {
                    continue;
                }
                CoopPuppet::Call c;
                c.function = base_ + addr::kRequestDelete;
                c.x[0] = slot.taken;
                c.x[1] = 0;
                Say(slot.actor + ": copy " + std::to_string(slot.key) + " deleted");
                {
                    std::lock_guard lock(mutex_);  // Sync must not take it for live
                    live_.erase(slot.key);
                }
                slot = Slot{};
                pending_ = Pending::remove;
                pending_slot_ = i;
                return c;
            }
        }
    }
    std::uint64_t manager = 0, create_default = 0;
    // design-copy-giveup-retry-0141: a slot whose create ended without an actor, its wait over, is asked again.
    const auto retry = std::find_if(slots_.begin(), slots_.end(), [this](const Slot& s) {
        return s.key != 0 && s.phase == Phase::waiting && s.retry_played_ms >= s.retry_after_ms &&
               Wanted(s.key) != nullptr;
    });
    // Row 622: no create while our Link is not in the world (a load, the title): asked once he is.
    // rca-trial-no-enemies-0144: a shut lasting 3 s with creates due is said once.
    if (InWorld()) {
        world_wait_since_ = 0;
        world_wait_said_ = false;
    } else if (!any_new && retry == slots_.end()) {
        world_wait_since_ = 0;
    } else if (world_wait_since_ == 0) {
        world_wait_since_ = now_ms == 0 ? 1 : now_ms;
    } else if (!world_wait_said_ && now_ms >= world_wait_since_ + 3000) {
        world_wait_said_ = true;
        const auto due = std::count_if(copies_.begin(), copies_.end(), [&](const Copy& c) { return Due(c, now_ms); });
        Say(std::to_string(std::max<std::ptrdiff_t>(due, 1)) + " copies wait: our Link is not in the world");
    }
    if ((!any_new && retry == slots_.end()) || !InWorld() || !ReadValue(guest, base_ + addr::kActorManagerPtr, manager) || manager == 0 ||
        !ReadValue(guest, base_ + addr::kGotCreateDefault, create_default)) {
        return std::nullopt;
    }
    if (retry != slots_.end()) {
        const std::size_t i = std::size_t(retry - slots_.begin());
        return CreateIn(guest, *Wanted(retry->key), i, manager, create_default, now_ms, retry->tries + 1);
    }
    for (const Copy& copy : copies_) {
        if (!Due(copy, now_ms)) {
            continue;
        }
        if (CoopProjectiles::IsImpact(copy.actor) || copy.actor == CastFieldStandIn("DinFire") ||
            copy.actor == StandIn("Weapon_Boomerang")) {
            // (design-trial-cool-abilities-0152 P2: boomerang_orbit asks for the pack's boomerang model by its name)
            // Issue 166: ours only; a pack without them never gets the create (row 343: nor the cast fields',
            // never the game's own ExpandFireField, which would burn and hit here).
            std::lock_guard lock(mutex_);
            // Not after kStandInTries drops in a row either (issue 198: the game
            // dropped every create of the impact actors so far).
            if (stand_ins_.count(copy.actor) == 0 || no_stand_in_.count(copy.actor) != 0) {
                started_.insert(copy.key);
                continue;
            }
        }
        if (StandInOnly(copy.actor) && !copy.real) {
            // Never the game's own lure: a fish here would go for it. (design-epona-native-seat-0144: a ride copy
            // asks for the game's own horse only with LICHII_COOP_HORSE_SEAT, its brain held, coop_ride.h.)
            std::lock_guard lock(mutex_);
            if (no_stand_in_.count(copy.actor) != 0) {
                started_.insert(copy.key);
                continue;
            }
            if (stand_ins_.count(std::string(StandIn(copy.actor))) == 0) {
                // The pack's stand-in list may not be known yet: wait, and
                // make it once it is (only when the list says none, drop it).
                if (!stand_ins_.empty()) {
                    started_.insert(copy.key);
                }
                continue;
            }
        }
        const auto free = std::find_if(slots_.begin(), slots_.end(),
                                       [](const Slot& s) { return s.key == 0; });
        // fix-longshot-water-unmade-0144: a long-lived kind (an enemy, a drop, ...) never takes the shot lane's
        // kShotSlots, so another player's shot is made even while those fill their own slots for a whole scene.
        // fix-trial-prop-base-run-faults-0152, fix-trial-powers-0152: the props, what the powers make, the drops and
        // the other players' bodies each have slots of their own (OwnSlots), and no other kind takes those.
        const Lane lane = LaneOf(copy.key, copy.prop);
        const std::size_t own = OwnSlots(lane);
        const auto alike = [lane, own](std::uint64_t key, bool prop) {  // (of the same share)
            const Lane other = LaneOf(key, prop);
            return own != 0 ? other == lane : OwnSlots(other) == 0;
        };
        const auto used = [this](auto of) {
            return std::size_t(std::count_if(slots_.begin(), slots_.end(),
                                             [&](const Slot& s) { return s.key != 0 && of(s); }));
        };
        const bool share_full = own != 0 ? used([&](const Slot& s) { return alike(s.key, s.prop); }) >= own
                                : lane == Lane::shot ? UsedCopySlots(true) >= kCopySlots
                                                     : LongLivedFull();
        if (free == slots_.end() || share_full) {
            // design-copy-giveup-retry-0141 (case F): asked the frame a slot frees; a long wait is said once.
            if (slots_full_since_ == 0) {
                slots_full_since_ = now_ms;
            } else if (!slots_full_said_ && now_ms - slots_full_since_ > kSlotsFullSayMs) {
                slots_full_said_ = true;
                const auto busy = [&](std::initializer_list<Phase> phases) {
                    return used([&](const Slot& s) {
                        return alike(s.key, s.prop) && std::find(phases.begin(), phases.end(), s.phase) != phases.end();
                    });
                };
                const auto waiting = std::count_if(copies_.begin(), copies_.end(), [&](const Copy& w) {
                    return alike(w.key, w.prop) && Due(w, now_ms);
                });
                Say(std::to_string(waiting) +
                    (lane == Lane::prop     ? " props"
                     : lane == Lane::runner ? " made actors"
                     : lane == Lane::drop   ? " drops"
                     : lane == Lane::body   ? " bodies"
                                            : " copies") + " wait for a free slot (" +
                    std::to_string(busy({Phase::creating, Phase::waiting, Phase::live})) + " of " +
                    std::to_string(own != 0 ? own : kCopySlots) + " busy: " +
                    std::to_string(busy({Phase::creating, Phase::waiting})) + " being made, " +
                    std::to_string(busy({Phase::live})) + " live" +
                    (own != 0 ? std::string(")") : "; " + std::to_string(kShotSlots) + " kept for shots)"));
            }
            if (free == slots_.end()) {
                return std::nullopt;  // all busy: next frame
            }
            continue;  // this kind's share is full: another kind later in the list may still have room
        }
        if (own != 0) {  // (the enemies may still wait: their clock goes on)
            return CreateIn(guest, copy, std::size_t(free - slots_.begin()), manager, create_default, now_ms, 1);
        }
        slots_full_since_ = 0;
        slots_full_said_ = false;
        return CreateIn(guest, copy, std::size_t(free - slots_.begin()), manager, create_default, now_ms, 1);
    }
    return std::nullopt;
}

// design-copy-giveup-retry-0141: one create call of a copy into slot i (Next's first ask, or a re-ask in its own slot).
std::optional<CoopPuppet::Call> Director::CreateIn(CoopPuppet::Guest& guest, const Copy& copy, std::size_t i,
                                                   std::uint64_t manager, std::uint64_t create_default,
                                                   std::uint64_t now_ms, int tries) {
    namespace addr = CoopPuppet::addr;
    const std::uint64_t b = SlotBase(i);
    // The create argument as the puppet director fills it (docs/puppet.md).
    std::array<std::uint8_t, 0x100> arg{};
    const std::array<float, 9> rotation =
        copy.rotation.value_or(std::array<float, 9>{1, 0, 0, 0, 1, 0, 0, 0, 1});
    const Vec3 scale{1.0f, 1.0f, 1.0f};
    std::memcpy(arg.data() + 0x00, copy.position.data(), 12);
    std::memcpy(arg.data() + 0x0c, rotation.data(), 36);
    std::memcpy(arg.data() + 0x30, scale.data(), 12);
    std::memcpy(arg.data() + 0x40, &create_default, 8);
    arg[0x98] = 1;
    // (issue 166: Copy::real is the game's own actor whatever the pack has)
    // Row 414 step 2: a held bomb is the game's own Item_Bomb when its holder's real Player's Lifter can hold it
    // (the held stand-in is not liftable: CoopLiftPlayer::object_hold::HeldBombIsGameBomb).
    // fix-owner5c-u6: a bomb only; no Lifter holds a bombchu copy (the hold candidate is Item_Bomb), so a held
    // bombchu is always its stand-in.
    const bool held_game_bomb =
        copy.held && CoopBombShare::IsBomb(copy.actor) && CoopLiftPlayer::object_hold::HeldBombIsGameBomb(
                         !HeldStandIn(copy.actor).empty(), CoopPuppet::ObjectHoldReady(copy.holder));
    std::string_view stand_in = copy.real || held_game_bomb || no_stand_in_.count(copy.actor) != 0
                                    ? std::string_view{}
                                : copy.held ? HeldStandIn(copy.actor)
                                            : StandIn(copy.actor);
    if (!stand_in.empty()) {
        std::lock_guard lock(mutex_);
        if (stand_ins_.count(std::string(stand_in)) == 0) {
            stand_in = {};  // the pack has none: never ask for an unknown actor
        }
    }
    // Issue 166: the stand-in that keeps the shootable's effect users,
    // when the pack has it and the game made it so far.
    bool effects = false;
    if (!stand_in.empty() && !copy.held && no_effects_.count(copy.actor) == 0) {
        const std::string_view with_effects = EffectStandIn(copy.actor);
        std::lock_guard lock(mutex_);
        if (!with_effects.empty() && stand_ins_.count(std::string(with_effects)) != 0) {
            stand_in = with_effects;
            effects = true;
        }
    }
    // Issue 198 (row 8): before it, the one that also plays the trail.
    bool trail = false;
    if (effects && no_trails_.count(copy.actor) == 0) {
        const std::string_view with_trail = TrailStandIn(copy.actor);
        std::lock_guard lock(mutex_);
        if (!with_trail.empty() && stand_ins_.count(std::string(with_trail)) != 0) {
            stand_in = with_trail;
            trail = true;
        }
    }
    const std::string name = stand_in.empty() ? copy.actor : std::string(stand_in);
    std::array<char, 0x40> text{};
    std::memcpy(text.data(), name.data(), std::min<std::size_t>(name.size(), 0x3f));
    if (!guest.Write(b, arg.data(), arg.size()) ||
        !guest.Write(b + 0x118, text.data(), text.size()) ||
        !WriteValue(guest, b + 0x100, b + 0x118) ||
        !WriteValue(guest, b + 0x108, std::uint64_t{0x40}) ||
        !WriteValue(guest, b + 0x110, std::uint64_t{0})) {
        return std::nullopt;
    }
    started_.insert(copy.key);
    Slot& slot = slots_[i];
    const std::string last = slot.reason;  // a re-ask's last end
    slot = Slot{};
    slot.key = copy.key;
    slot.actor = name;
    slot.copy_of = copy.actor;
    slot.prop = copy.prop;
    slot.stand_in = !stand_in.empty();
    slot.effects = effects;
    slot.trail = trail;
    slot.phase = Phase::creating;
    slot.since_ms = now_ms;
    slot.tries = tries;
    slot.scene = scene_now_;
    enemy_slots_full_.store(LongLivedFull(), std::memory_order_relaxed);
    CoopPuppet::Call c;
    c.function = base_ + addr::kCreate;
    c.x[0] = manager;
    c.x[1] = b + 0x100;
    c.x[2] = b;
    c.x[3] = b + 0x110;
    c.x[4] = 1;
    pending_ = Pending::create;
    pending_slot_ = i;
    Say(name + ": create copy " + std::to_string(copy.key) +
        (tries > 1 ? " (try " + std::to_string(tries) + ", last: " + last + ")" : ""));
    return c;
}

#ifndef LICHII_COOP

Director& TheDirector() {
    static Director director;
    return director;
}

} // namespace CoopSpawn

#else  // the hook, built into the emulator

} // namespace CoopSpawn

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <unordered_map>

#include "common/fs/path_util.h"
#include "coop_pack_dir.h"
#include "common/logging.h"
#include "core/arm/debug.h"
#include "core/core.h"
#include "core/hle/kernel/k_process.h"
#include "core/loader/loader.h"
#include "core/memory.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop/host/game_flags.hpp"
#include "coop/host/player_reader.hpp"
#include "coop_dbno_body.h"
#include "coop_boss_native.h"  // NoteOwnShotEnd (issue 150)
#include "coop_weak_point_log.h"  // build-boss-weak-points-p0-0152: log lines only
#include "coop_objects.h"  // OurLinkActor (row 177)
#include "coop_flags.h"  // EmulatorMemory
#include "coop_pvp_game.h"
#include "coop_quest.h"  // LiveStep (audit-minigames-coop-0152)
#include "coop_core_switches.h"
#include "coop_svc.h"
#include "coop_rogue_effects_make.h"  // Trial of Courage P1b: effect copies (N4)
#include "coop_rogue_items_game.h"   // weapon looks P5: LookBits

namespace CoopSpawn {
namespace {

constexpr u64 kOcarinaProgramId = 0x0400486024DEC000ULL;
constexpr std::array<u8, 8> kGameBuildId{0xe0, 0xf3, 0xcc, 0xfa, 0xf5, 0x00, 0x65, 0xae};
// The live actor list, as coop_objects.cpp walks it (docs/objects.md).
constexpr u64 kManagerLists = 0x118;
constexpr u64 kListHead = 0x670;
constexpr u64 kListCount = 0x10;
constexpr u64 kNodeOwner = 0x10;
constexpr u64 kActorNode = 0x538;
constexpr u64 kActorName = 0x260;
constexpr u64 kAsSlotRate = 0xd4;  // AS slot rate f32 (docs/puppet.md "Animation")
constexpr std::size_t kMaxWalk = 8192;

bool On() {
    static const bool on = CoopCoreSwitches::Spawn();   // on unless =0 (coop_core_switches.h, defaults-sweep-0121)
    return on;
}

class Glue {
    // build-boss-weak-points-p0-0152 (log lines only): with a boss in the objects walk, where our shots ended and every
    // bomb of this walk (coop_weak_point_log.h); then the lines due, hit records of any enemy too.
    void NoteWeakPoints(const std::vector<Seen>& seen, const std::map<std::uint64_t, std::uint64_t>& live,
                        const std::vector<coop::protocol::Message>& send) {
        CoopWeakPointLog::Log& log = CoopWeakPointLog::TheLog();
        const std::uint64_t now = CoopEvery::NowUs();
        if (log.BossHere(now)) {
            for (const auto& at : sync_.ReturnTurns()) {
                log.ShotEnd("return shot", "turned", at, now);
            }
            for (const auto& f : sync_.Flights()) {
                Vec3 at = f.last_at;
                for (const auto& m : send) {
                    if (const auto* gone = std::get_if<coop::protocol::ObjectRemove>(&m); gone && gone->id == f.id) {
                        at = gone->position;
                    }
                }
                log.ShotEnd(f.name,
                            f.reason == coop::protocol::RemoveReason::hit        ? "hit"
                            : f.reason == coop::protocol::RemoveReason::exploded ? "exploded"
                                                                                 : "gone",
                            at, now);
            }
            std::vector<CoopWeakPointLog::Bomb> bombs;
            for (const Seen& s : seen) {
                if (CoopBombShare::IsBomb(s.name) || CoopBombShare::IsBombchu(s.name)) {
                    const bool copy = std::any_of(live.begin(), live.end(),
                                                  [&s](const auto& made) { return made.second == s.address; });
                    bombs.push_back({s.address, s.name, s.position, copy});
                }
            }
            log.Bombs(bombs, now);
        }
        for (const auto& line : log.Take(now)) {
            LOG_INFO(Core, "coop: weak point: {}", line);
        }
    }

public:
    void Frame(Core::System& system, coop::host::Session* session,
               const std::optional<std::string>& scene, u64 now_us) {
        // design-copy-giveup-retry-0141 rule E: the director's creates end on a scene change, solo too (before any
        // early return; "" = no scene read this frame, which ends nothing).
        TheDirector().SetScene(scene.value_or(std::string{}));
        TheDirector().SetInEvent(CoopObjects::LocalEvent());
        if (session == nullptr || !scene || scene->empty() || now_us == 0 || !Ready(system)) {
            // Row 953 review: no walk, no count (a session's last count would stay in the solo line).
            CoopBodyCount::Set(CoopBodyCount::Field::game_actors, 0);
            // Row 622: no scene, so our Link is not in the world (no stale actor). rca-trial-no-enemies-0144: alone
            // (a Trial run) nobody else tells him: the Link CoopObjects' walk noted (CoopObjects::Share runs first).
            const bool has_scene = scene && !scene->empty();
            if (const auto link = LinkToTell(has_scene, session != nullptr,
                                             has_scene ? CoopObjects::OurLinkActor() : std::nullopt)) {
                TheDirector().SetOurLink(*link);
            }
            if (active_) {
                sync_.Reset();
                CoopRogueMake::TheEffectCopies().Set({});  // Trial of Courage P1b: no copies of effect actors now
                CoopShotReflect::TheQueue().Reset();
                CoopProjectiles::TheLures().Set({});
                CoopPose::SetSources(CoopPose::SourceKind::shot, {});  // anim-sync-all P2
                TheDirector().SetInput(0, {});
                active_ = false;
            }
            return;
        }
        auto& memory = system.ApplicationMemory();
        std::vector<Seen> seen;
        std::vector<Seen> fields;  // row 343
        if (!Walk(memory, seen, fields)) {
            return;  // the list changed under us
        }
        const u8 self =
            session->with_client([](coop::net::Client& c) { return c.player_number(); });
        if (self == 0) {
            return;
        }
        active_ = true;
        // Phase 2: a bomb's vtable, so a blow or a delete is sure of it; fix-owner5b-u4: a bombchu's always (its
        // blow at a puppet's touch).
        for (Seen& s : seen) {
            if ((sync_.BombShare() && CoopBombShare::IsBomb(s.name)) || CoopBombShare::IsBombchu(s.name)) {
                s.vtable = Get<u64>(memory, s.address).value_or(0);
            }
        }
        {
            // fix-owner5b-u4: the other players' drawn puppets, for our bombchus' touch (only with one on the list).
            std::vector<std::pair<std::uint8_t, Vec3>> puppets;
            if (std::any_of(seen.begin(), seen.end(), [this](const Seen& s) {
                    return CoopBombShare::IsBombchu(s.name) || (mouth_take_ && CoopBombShare::IsBomb(s.name));
                })) {
                for (std::uint8_t p = 1; p <= coop::protocol::kMaxPlayers; ++p) {
                    if (p == self) {
                        continue;
                    }
                    if (const auto at = CoopPuppet::ShownPlace(p)) {
                        puppets.emplace_back(p, *at);
                    }
                }
            }
            sync_.SetPuppetPlaces(std::move(puppets));
        }
        Shots(memory, now_us);
        std::vector<coop::protocol::Message> send;
        std::vector<Copy> copies;
        {
            // Issue 169: our Link's place tells which of our bombs is held.
            CoopHook::EmulatorMemory game(memory, main_);
            sync_.SetLink(coop::host::PlayerReader(game).read_position());
        }
        // Enemy shots: who owns the enemies (coop_objects' last walk).
        sync_.SetShooters(CoopEnemyShots::Shooters(now_us));
        sync_.SetRockOwner(self, CoopEnemyShots::RockOwner(now_us));  // fix-dmt-rocks-0144
        sync_.SetHide(CoopEnemyShots::HideOn());
        sync_.CastFields(fields);  // row 343: our Link's casts, before Tick (a scene change ends them there)
        sync_.SetLiftedByUs(TheDirector().LiftedByUs());  // bomb-putaway-0131: our Lifter's hold, the take
        sync_.SetOurHeld(TheDirector().OurHeld());  // row 390: our own bombs' hold, the game's word
        sync_.SetHeldStandIns(TheDirector().HeldStandInsLive());  // row 501 F3a
        sync_.SetHeldChuStandIn(TheDirector().HeldStandInReady("Item_Bombchu"));  // fix-owner5c-u6
        sync_.SetOwnBowling(sync_.HasBombchuCopy() &&
                            CoopBombShare::OwnBowlingRound(CoopQuest::LiveStep(
                                [&memory](std::uint64_t at, void* out, std::size_t size) {
                                    if (at < 0x1000 || !memory.IsValidVirtualAddressRange(at, size)) {
                                        return false;
                                    }
                                    memory.ReadBlockUnsafe(at, out, size);
                                    return true;
                                },
                                main_, CoopBombShare::kBowling)));
        const auto live = TheDirector().Live();
        sync_.SetRunnerMade(Director::RogueAddresses(live));  // Trial of Courage P1b: the Runner's own (empty: no run)
        {
            // design-trial-weapon-looks-0144 P5: our things' look bits, sent with them (component 40).
            std::array<std::uint8_t, 8> by_kind{};
            for (std::size_t k = 0; k < by_kind.size(); ++k) {
                by_kind[k] = CoopRogueItemsGame::LookBits(
                    CoopWeaponLook::ShotItem(static_cast<CoopProjectiles::Kind>(k)));
            }
            const auto made = CoopWeaponLookGame::MadeBits();
            sync_.SetShotLooks(by_kind, std::map<std::uint64_t, std::uint8_t>(made.begin(), made.end()));
        }
        sync_.SetMouth(mouth_take_ ? CoopWeakPoint::TheMouth().Now(CoopEvery::NowUs()) : std::nullopt);
        sync_.Tick(*scene, self, now_us, seen, live, send, copies);
        CoopWeakPoint::TheMouthBombs().Note(sync_.MouthBombs(), CoopEvery::NowUs());  // for his bomb slot
        for (const auto& end : sync_.TakeShotEnds()) {
            CoopWeakPoint::TheShotEnds().Add(end);
        }
        CoopRogueMake::TheEffectCopies().Set(sync_.EffectCopyAddresses());  // P1b (N4): read by the Life step
        for (const std::int32_t dropped : CoopRogueMake::TheEffectCopies().TakeDropped()) {
            LOG_INFO(Core, "coop: rogue: a copy of another player's effect hit our Link: dropped {} (PvP off)", dropped);
        }
        // Row 177 (coop_shot_reflect.h): shots sent back. Ours in another game: the game's own call here (the
        // caller below); another player's sent back by our Link here: told to its owner.
        TheDirector().SetOurLink(CoopObjects::OurLinkActor().value_or(0));
        sync_.SendReflected(TheDirector().TakeReflected(), send);
        for (const auto& ask : sync_.TakeReflectAsks()) {
            std::vector<u64> makers;
            for (const auto& shooter : CoopEnemyShots::Shooters(now_us)) {
                if (shooter.owner == CoopEnemyShots::Owner::ours && shooter.address != 0) {
                    makers.push_back(shooter.address);
                }
            }
            LOG_INFO(Core, "coop: shots: P{} sent our {} {:#x} back in its game: asking ours ({} of our enemies)",
                     ask.player, ask.name, ask.address, makers.size());
            CoopShotReflect::TheQueue().Ask(ask.address, ask.name, std::move(makers), main_);
        }
        for (const auto& note : CoopShotReflect::TheQueue().TakeNotes()) {
            LOG_INFO(Core, "coop: shots: {}", note);
        }
        for (const auto& d : sync_.EnemyShotsDecided()) {
            const char* verdict = CoopEnemyShots::IsSplitShot(d.name)
                                      ? "kept here (a split shot: each game's own, never sent)"
                                  : CoopEnemyShots::IsShooterBall(d.name)
                                      ? "kept here (a rally ball: every game's Shooter makes the owner's shot)"
                                      : CoopEnemyShots::NameOf(d.verdict);
            LOG_INFO(Core, "coop: shots: enemy shot {} at {:.2f} {:.2f} {:.2f}: {}", d.name,
                     d.position[0], d.position[1], d.position[2], verdict);
        }
        TheDirector().SetDoomed(sync_.Doom());
        TheDirector().SetBlowOwn(sync_.BlowOwn());
        for (const auto& note : sync_.BombNotes()) {
            if (note.starts_with("seen: ")) {
                LOG_INFO(Core, "coop: {}", note);  // a proof line (coop_seen.h)
            } else {
                LOG_INFO(Core, "coop: bombs: {}", note);
            }
        }
        for (const auto& note : sync_.OwnNotes()) {
            LOG_INFO(Core, "coop: spawn: {}", note);  // design-farore-puppet (Not proven 4)
        }
        if (const auto held = std::make_pair(sync_.HeldMine(), sync_.HeldCopies()); held != logged_held_) {
            LOG_INFO(Core, "coop: shots: bombs held: {} of ours, {} copies in other players' hands",
                     held.first, held.second);
            logged_held_ = held;
        }
        for (const auto& f : sync_.MadeUpFlights()) {
            LOG_INFO(Core,
                     "coop: shots: our {} #{:#x} did not move in its place after the shot: its "
                     "flight is sent from the shot, from {:.2f} {:.2f} {:.2f} at {:.1f} {:.1f} "
                     "{:.1f} m/s",
                     f.name, f.id.value, f.from[0], f.from[1], f.from[2], f.velocity[0],
                     f.velocity[1], f.velocity[2]);
        }
        CoopProjectiles::TheLures().Set(sync_.OwnLures());  // issue 151, for the objects sync
        // anim-sync-all P2: our hookshot tips (PoseStandIn: the chain) go as poses of their own skeleton while they
        // are on the list. Only those: CoopPose sends every bone of a source (never-sent first, all again each
        // kBoneRefreshMs) whether it moves or not, so a seed, arrow, lure or boomerang would only take the chain's share.
        CoopPose::SetSources(CoopPose::SourceKind::shot, sync_.PoseSources());
        if (const auto anchor = CoopDbno::Body::Anchor()) {
            // Issue 337: the game's own CrawlAnchor at our downed child (coop_dbno_body.h), ours only.
            Copy a;
            a.key = CoopDbno::Body::kAnchorKey + anchor->down;
            a.remakes = CoopDbno::Body::kAnchorRemakes;
            a.actor = std::string(CoopDbno::Body::kAnchorActor);
            a.position = anchor->position;
            a.rotation = anchor->rotation;
            a.real = true;
            copies.push_back(std::move(a));
        }
        TheDirector().SetInput(main_, std::move(copies));
        if (const auto fuse = sync_.Fuse().Fuse(); fuse && fuse != logged_fuse_) {
            LOG_INFO(Core, "coop: shots: our bombs' fuse is {:.2f} s", double(*fuse) / 1e6);
            logged_fuse_ = fuse;
        }
        if (sync_.Landed() != logged_landed_) {
            logged_landed_ = sync_.Landed();
            LOG_INFO(Core, "coop: shots: copy held where the owner's shot hit ({} so far)",
                     logged_landed_);
        }
        if (sync_.HitEffects() != logged_hit_effects_) {
            logged_hit_effects_ = sync_.HitEffects();
            LOG_INFO(Core, "coop: shots: the game's own hit effect asked for where copies landed ({} so far)",
                     logged_hit_effects_);
        }
        if (sync_.Impacts() != logged_impacts_) {
            logged_impacts_ = sync_.Impacts();
            LOG_INFO(Core, "coop: shots: impact actors asked for where copies landed ({} so far)",
                     logged_impacts_);
        }
        if (sync_.BlownOnTime() != logged_blown_) {
            logged_blown_ = sync_.BlownOnTime();
            LOG_INFO(Core, "coop: shots: bomb copy blown on the owner's fuse ({} so far)",
                     logged_blown_);
        }
        // Row 164 follow-up: our boomerang's or hookshot's turn, read on the walk it happened (its hit or hold), so a
        // boss copy there still has its skipped stun within its look-back (coop_boss_native.h kLookBackSteps).
        for (const auto& at : sync_.ReturnTurns()) {
            CoopBossNative::TheTable().NoteOwnShotEnd(at);
        }
        for (const auto& f : sync_.Flights()) {
            LOG_INFO(Core,
                     "coop: shots: our {} #{:#x} gone (reason {}) after {} ms: went {:.2f} m from "
                     "where it was made, top speed {:.1f} m/s{}, bounced {} times, last at {:.2f} {:.2f} {:.2f} ({})",
                     f.name, f.id.value, static_cast<int>(f.reason), f.lived_us / 1000, f.far,
                     f.top_speed,
                     f.made_up ? ", shot (flight made up)" : f.shot ? ", shot" : "", f.bounces, f.last_at[0],
                     f.last_at[1], f.last_at[2],
                     f.over_feet ? fmt::format("{:+.2f} m over our Link's feet", *f.over_feet) : "no Link read");
            // Row 164 follow-up (the audit's stun gap): the boomerang and the hookshot come back, so they never end
            // at what they hit. Their turn (the farthest point) is where they hit or held: a boss copy within reach
            // of it takes it as our hit, as a seed's end (Barinade's stem and jellyfish, Morpha's nucleus, the Flare
            // Dancer's core; coop_boss_native.h NoteOwnShotEnd).
            // Read while it flew (ReturnTurns, below the walk); here only one that went before its turn was read
            // (gone at its farthest point: held in place, or lost).
            if (!f.made_up && !f.turn_seen && f.far >= kReturnShotMinFarM && IsReturnShot(f.name)) {
                CoopBossNative::TheTable().NoteOwnShotEnd(f.far_at);
            }
            // PvP (coop_pvp_game.h): a shot that hit something or went off, where
            // its remove says it ended, may have reached another player's Link.
            const auto* info = CoopProjectiles::Find(f.name);
            if (info == nullptr || f.made_up ||
                (f.reason != coop::protocol::RemoveReason::hit &&
                 f.reason != coop::protocol::RemoveReason::exploded)) {
                continue;
            }
            for (const auto& m : send) {
                if (const auto* r = std::get_if<coop::protocol::ObjectRemove>(&m); r && r->id == f.id) {
                    // Issue 150: a boss copy there takes it as our hit (its own stun; coop_boss_native.h).
                    CoopBossNative::TheTable().NoteOwnShotEnd(r->position);
                    CoopPvp::OwnShot(CoopProjectiles::CauseOf(info->kind), r->position);
                }
            }
        }
        NoteWeakPoints(seen, live, send);  // log lines only (coop_weak_point_log.h)
        if (send.empty()) {
            return;
        }
        session->with_client([&](coop::net::Client& c) {
            for (const auto& m : send) {
                const bool sent = c.send(m);
                if (const auto* s = std::get_if<coop::protocol::ObjectSpawn>(&m)) {
                    const Vec3 at = s->state.position.value_or(Vec3{});
                    // fix-owner5b-u4: held=1 when it goes out in our Link's hands (a bomb or a bombchu).
                    LOG_INFO(Core, "coop: spawn: sent {} #{:#x} at {:.2f} {:.2f} {:.2f}{} fuse {:.2f} held={}{}",
                             s->actor, s->id.value, at[0], at[1], at[2],
                             s->state.rotation ? " turned" : "", s->state.fuse.value_or(-1.0f),
                             s->state.state && (*s->state.state & coop::protocol::object_state::held) != 0 ? 1 : 0,
                             sent ? "" : " (not sent)");
                } else if (const auto* r = std::get_if<coop::protocol::ObjectRemove>(&m)) {
                    LOG_INFO(Core, "coop: spawn: sent remove #{:#x} reason {}{}", r->id.value,
                             static_cast<int>(r->reason), sent ? "" : " (not sent)");
                } else if (const auto* t = std::get_if<coop::protocol::BombTake>(&m)) {
                    LOG_INFO(Core, "coop: bombs: sent BOMB_TAKE #{:#x} epoch {}{}", t->id.value, t->epoch,
                             sent ? "" : " (not sent)");
                } else if (const auto* h = std::get_if<coop::protocol::HandoverState>(&m)) {
                    LOG_INFO(Core, "coop: bombs: sent HANDOVER_STATE #{:#x} fuse {:.2f}{}", h->id.value,
                             h->state.fuse.value_or(-1.0f), sent ? "" : " (not sent)");
                }
            }
        });
    }

    void Receive(const coop::protocol::Message& m) {
        if (const auto* s = std::get_if<coop::protocol::ObjectSpawn>(&m)) {
            LOG_INFO(Core, "coop: spawn: got {} #{:#x} from P{}", s->actor, s->id.value,
                     s->player_number);
        } else if (const auto* r = std::get_if<coop::protocol::ObjectRemove>(&m)) {
            LOG_INFO(Core, "coop: spawn: got remove #{:#x} reason {}", r->id.value,
                     static_cast<int>(r->reason));
        }
        sync_.Receive(m);
    }

private:
    // Issue 158: a seed or an arrow let go now, from its ammo count.
    void Shots(Core::Memory::Memory& memory, u64 now_us) {
        CoopHook::EmulatorMemory flag_memory(memory, main_);
        coop::host::GameFlags flags(flag_memory);
        using CoopProjectiles::Kind;
        for (const auto& [kind, actor] : {std::pair{Kind::seed, "Shootable_DekuSeed"},
                                          std::pair{Kind::arrow, "NormalArrow"}}) {
            const auto count = flags.get_int(CoopProjectiles::AmmoFlag(kind));
            if (kind == Kind::seed) {
                // A stash: phase 2's taken bombs and (row 390) our own, so always read (the put-away is the
                // game's own, share on or off). PouchData.Item_Bomb.StockNum (coop/host game_items.cpp).
                sync_.SetPouch(flags.get_int(0xdb1bcd4f), now_us);
                // fix-owner5b-u4: PouchData.Item_Bombchu.StockNum (game_items.cpp), a bombchu's put-away.
                sync_.SetChuPouch(flags.get_int(0xdf7c517a), now_us);
            }
            if (ammo_.Dropped(kind, count)) {
                const bool found = sync_.Shot(actor, now_us);
                LOG_INFO(Core, "coop: shots: our {} let go ({} left){}", actor, count.value_or(-1),
                         found ? "" : ", none of ours nocked on the list");
            }
        }
    }

    static std::optional<std::string> Env(const char* name) {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t size = 0;
        if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
            return std::nullopt;
        }
        std::string out(value);
        std::free(value);
        return out;
#else
        const char* v = std::getenv(name);
        return v ? std::optional<std::string>(v) : std::nullopt;
#endif
    }

    // LICHII_COOP_SHOT_AXIS (0 to 5, default 2) and LICHII_COOP_SHOT_SPEED
    // (m/s): how a made-up flight goes (Sync::SetShots).
    static Sync::ShotSettings ShotSettingsFromEnv() {
        Sync::ShotSettings s;
        if (const auto axis = Env("LICHII_COOP_SHOT_AXIS");
            axis && axis->size() == 1 && (*axis)[0] >= '0' && (*axis)[0] <= '5') {
            s.axis = (*axis)[0] - '0';
        }
        if (const auto speed = Env("LICHII_COOP_SHOT_SPEED")) {
            char* end = nullptr;
            const float v = std::strtof(speed->c_str(), &end);
            if (end != speed->c_str() && v > 0.0f && v < 500.0f) {
                s.speed = v;
            }
        }
        return s;
    }

    bool Ready(Core::System& system) {
        auto* process = system.ApplicationProcess();
        if (process == nullptr || system.GetApplicationProcessProgramID() != kOcarinaProgramId) {
            return false;
        }
        const auto& build = system.GetApplicationProcessBuildID();
        if (std::memcmp(build.data(), kGameBuildId.data(), kGameBuildId.size()) != 0) {
            return false;
        }
        if (process != process_) {
            process_ = process;
            main_ = FindMain(system, process);
            names_.clear();
            sync_.Reset();
            sync_.SetSetter(SetterOn());
            sync_.SetShots(ShotSettingsFromEnv());
            // Native puppets phase 2: a bomb changes hands. On by default (row
            // 308, owner want: take another player's bomb, put it away = +1);
            // LICHII_COOP_BOMB_SHARE=0 turns it off.
            sync_.SetBombShare(Env("LICHII_COOP_BOMB_SHARE").value_or("1") != "0");
            if (sync_.BombShare()) {
                LOG_INFO(Core, "coop: bombs: LICHII_COOP_BOMB_SHARE=1: a lifted bomb changes hands");
            } else {
                LOG_INFO(Core, "coop: bombs: LICHII_COOP_BOMB_SHARE=0: other players' bombs stay theirs");
            }
            mouth_take_ = CoopWeakPoint::KeyOn(std::getenv("LICHII_COOP_BOSS_BOMB_TAKE"));
            LOG_INFO(Core, "coop: bombs: another player's bomb before our inhaling King Dodongo: {}",
                     mouth_take_ ? "taken" : "left theirs (LICHII_COOP_BOSS_BOMB_TAKE=0)");
            // Issue 166: the hit effect is the copy's own, through the game's
            // emit; the impact actors (never made by the game) only on request.
            sync_.SetImpacts(Env("LICHII_COOP_SHOT_IMPACTS").value_or("0") == "1");
            {
                const std::string effects = Env("LICHII_COOP_SHOT_EFFECTS").value_or("1");
                sync_.SetHitEffects(effects == "0"      ? Sync::HitEffectMode::off
                                    : effects == "real" ? Sync::HitEffectMode::real
                                                        : Sync::HitEffectMode::copy);
                if (effects == "real") {
                    LOG_WARNING(Core, "coop: shots: LICHII_COOP_SHOT_EFFECTS=real: the game's own shot is made where "
                                      "copies land (a test route: watch for second hits and switches)");
                }
            }
            ammo_.Reset();
            LOG_INFO(Core, "coop: spawn: on, main at {:#x}, projectile setter {}", main_,
                     SetterOn() ? "on" : "off");
        }
        return main_ != 0;
    }

    static u64 FindMain(Core::System& system, Kernel::KProcess* process) {
        Loader::AppLoader::Modules modules;
        if (system.GetAppLoader().ReadNSOModules(modules) != Loader::ResultStatus::Success ||
            modules.empty()) {
            modules = Core::FindModules(process);
        }
        for (const auto& [address, name] : modules) {
            if (name == "main" || name.starts_with("main.")) {
                return address;
            }
        }
        return GetInteger(Core::FindMainModuleEntrypoint(process));
    }

    template <typename T>
    static std::optional<T> Get(Core::Memory::Memory& memory, u64 address) {
        if (address < 0x1000 || !memory.IsValidVirtualAddressRange(address, sizeof(T))) {
            return std::nullopt;
        }
        T value{};
        memory.ReadBlockUnsafe(address, &value, sizeof(T));
        return value;
    }

    static std::string Name(Core::Memory::Memory& memory, u64 actor) {
        const auto p = Get<u64>(memory, actor + kActorName);
        std::array<char, 64> buf{};
        if (!p || !memory.IsValidVirtualAddressRange(*p, buf.size())) {
            return "?";
        }
        memory.ReadBlockUnsafe(*p, buf.data(), buf.size() - 1);
        return std::string(buf.data(), strnlen(buf.data(), buf.size()));
    }

    // Issue 169: an actor's AS slot 0 (command, frame, rate), as the objects
    // sync reads an enemy's (docs/puppet.md "Animation").
    static std::optional<coop::protocol::Animation> Slot0(Core::Memory::Memory& memory, u64 actor) {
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
        coop::protocol::Animation a;
        a.name = std::string(buf.data(), strnlen(buf.data(), buf.size()));
        if (a.name.empty() || a.name.size() > coop::protocol::kMaxAnimationChars) {
            return std::nullopt;
        }
        a.frame = *frame;
        a.rate = *rate;
        return a;
    }

    // fix-dmt-rocks-0144: a rolling rock of a trail rock's name with a placement hash is placed (the world sync's
    // movable, CoopWorld::IsRoller), never a spawner's rock. Unread: taken as made (the spawners' rocks have none).
    static bool PlacedRock(Core::Memory::Memory& memory, u64 a, std::string_view name) {
        if (!CoopEnemyShots::IsTrailRock(name)) {
            return false;
        }
        constexpr u64 kActorPlacement = 0x3d8;  // (coop_objects.cpp's)
        constexpr u64 kPlacementHash = 0x88;
        const auto placement = Get<u64>(memory, a + kActorPlacement);
        if (!placement || *placement == 0 || !memory.IsValidVirtualAddressRange(*placement + kPlacementHash, 8)) {
            return false;
        }
        const auto hash = Get<u64>(memory, *placement + kPlacementHash);
        return hash && *hash != 0 && *hash != ~u64{0};
    }

    // The shared made actors on the list. False when the list changed under us.
    bool Walk(Core::Memory::Memory& memory, std::vector<Seen>& out, std::vector<Seen>& fields) {
        const auto manager = Get<u64>(memory, main_ + CoopPuppet::addr::kActorManagerPtr);
        const auto lists =
            manager && *manager != 0 ? Get<u64>(memory, *manager + kManagerLists) : std::nullopt;
        if (!lists || *lists == 0) {
            return false;
        }
        const u64 head = *lists + kListHead;
        const auto count = Get<u32>(memory, head + kListCount);
        if (!count) {
            return false;
        }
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
                const bool flower = IsBombFlower(name);
                if (!CastFieldKey(name).empty()) {  // row 343: our Link's cast (Sync::CastFields)
                    Seen f;
                    f.address = a;
                    f.name = name;
                    for (std::size_t i = 0; i < 3; ++i) {
                        f.position[i] =
                            Get<float>(memory, a + CoopPuppet::addr::kActorPosition + 4 * i).value_or(0.0f);
                    }
                    fields.push_back(std::move(f));
                } else if ((IsShared(name) || flower) && !PlacedRock(memory, a, name)) {
                    Seen s;
                    s.address = a;
                    s.name = flower ? std::string("Item_Bomb") : name;  // row 332: shared as a bomb
                    s.flower = flower;
                    for (std::size_t i = 0; i < 3; ++i) {
                        s.position[i] =
                            Get<float>(memory, a + CoopPuppet::addr::kActorPosition + 4 * i)
                                .value_or(0.0f);
                    }
                    if (const u64 r = a + CoopPuppet::addr::kActorRotation;
                        memory.IsValidVirtualAddressRange(r, sizeof(CoopPuppet::Mat3))) {
                        CoopPuppet::Mat3 m{};
                        memory.ReadBlockUnsafe(r, m.data(), sizeof(m));
                        s.rotation = m;
                    }
                    if (Animated(s.name)) {
                        // Issue 169: the fuse's blink; issue 85: the hook's chain.
                        s.animation = Slot0(memory, a);
                    }
                    if (CoopEnemyShots::IsEnemyShot(s.name) || CoopEnemyShots::IsTrailRock(s.name)) {
                        s.vtable = Get<u64>(memory, a).value_or(0);  // checked again at a delete
                    }
                    if (Explodes(s.name)) {
                        // Row 390: its own id, for our Lifter's held id (Sync::Hands).
                        s.actor_id = Get<u32>(memory, a + CoopLiftPlayer::held::kActorId)
                                         .value_or(CoopLiftPlayer::held::kNoId);
                    }
                    out.push_back(std::move(s));
                }
                names.emplace(a, std::move(name));
            }
            node = Get<u64>(memory, *node);
        }
        if (!node || walked != *count) {
            return false;
        }
        names_ = std::move(names);
        CoopBodyCount::Set(CoopBodyCount::Field::game_actors, *count);  // row 953: every actor on the game's list
        return true;
    }

    static bool SetterOn() {
        static const bool on = [] {
#ifdef _WIN32
            char* value = nullptr;
            std::size_t size = 0;
            if (_dupenv_s(&value, &size, "LICHII_COOP_SHOTS_SETTER") != 0 || value == nullptr) {
                return true;
            }
            const bool off = std::string_view(value) == "0";
            std::free(value);
            return !off;
#else
            const char* v = std::getenv("LICHII_COOP_SHOTS_SETTER");
            return v == nullptr || std::string_view(v) != "0";
#endif
        }();
        return on;
    }

    Sync sync_;
    bool mouth_take_ = true;  // LICHII_COOP_BOSS_BOMB_TAKE
    CoopProjectiles::AmmoWatch ammo_;
    std::optional<std::uint64_t> logged_fuse_;
    std::size_t logged_blown_ = 0;
    std::size_t logged_landed_ = 0;
    std::size_t logged_impacts_ = 0;
    std::size_t logged_hit_effects_ = 0;
    std::pair<std::size_t, std::size_t> logged_held_{0, 0};
    bool active_ = false;
    Kernel::KProcess* process_ = nullptr;
    u64 main_ = 0;
    std::unordered_map<u64, std::string> names_;
};

Glue& TheGlue() {
    static Glue glue;
    return glue;
}

} // namespace

Director& TheDirector() {
    static Director director(
        [](const std::string& text) { LOG_INFO(Core, "coop: {}", text); });
    static const bool wired = [] {
        director.SetOnMade([](std::uint64_t key) {
            if ((key & ~std::uint64_t{0xffffffff}) == CoopDbno::Body::kAnchorKey) {
                // Issue 337: our downed child's Crawl is asked only once this down's anchor is live.
                CoopDbno::Body::AnchorLive(static_cast<std::uint32_t>(key - CoopDbno::Body::kAnchorKey));
            }
        });
        return true;
    }();
    (void)wired;
    return director;
}

// The stand-ins the installed puppet pack has (issue 85): every mod folder's
// coop_puppet.json under load/<title id>. None found: no stand-in is asked for.
std::set<std::string> PackStandIns() {
    std::set<std::string> names;
    std::error_code ec;
    const auto title = CoopPackDir::ModsDir();
    // ++ with an error_code: a folder gone or denied mid-scan ends the scan instead of throwing.
    for (std::filesystem::directory_iterator it(title, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& mod = *it;
        std::ifstream in(mod.path() / "coop_puppet.json", std::ios::binary);
        if (!in) {
            continue;
        }
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        names.merge(StandInsIn(text));
    }
    return names;
}

void UseDirector() {
    static const bool registered = [] {
        auto names = PackStandIns();
        std::string list;
        for (const auto& n : names) {
            list += (list.empty() ? "" : ", ") + n;
        }
        LOG_INFO(Core, "coop: spawn: stand-ins in the puppet pack: {}",
                 list.empty() ? "none (copies are the game's own actors; rebuild the puppet pack)" : list);
        TheDirector().SetStandIns(std::move(names));
        CoopSvc::AddCaller(CoopCallerOrders::kSpawn, [](CoopPuppet::Guest& guest, bool after_call,
                                  std::uint64_t result, std::uint64_t now_ms) {
            return TheDirector().Step(guest, after_call, result, now_ms);
        });
        // Row 177: another player's swing or guard sent one of our shots back (coop_shot_reflect.h).
        CoopSvc::AddCaller(CoopCallerOrders::kShotReflect, [](CoopPuppet::Guest& guest, bool after_call,
                                  std::uint64_t result, std::uint64_t) {
            return CoopShotReflect::TheQueue().Step(guest, after_call, result);
        });
        return true;
    }();
    (void)registered;
}

void Frame(Core::System& system, coop::host::Session* session,
           const std::optional<std::string>& scene, std::uint64_t server_now_us) {
    if (On()) {
        UseDirector();
        TheGlue().Frame(system, session, scene, server_now_us);
    }
}

void NoTeller() {
    if (On()) {
        TheDirector().ForgetOurLink();
    }
}

void OnEvent(const coop::net::Event& event) {
    if (On() && event.kind == coop::net::EventKind::message) {
        TheGlue().Receive(event.message);
    }
}

} // namespace CoopSpawn

#endif  // LICHII_COOP
