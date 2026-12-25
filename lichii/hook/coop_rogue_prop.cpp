// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_rogue_prop.h"

#include <algorithm>
#include <cmath>

namespace CoopRogueProp {

namespace {
constexpr float kViewConeCos = 0.5f;  // as the spawner's cone: 60 degrees each side ...
constexpr float kViewM = 25.0f;       // ... to 25 m
}  // namespace

Kind KindOfActor(std::string_view actor) {
    if (actor == kTorch) return Kind::torch;
    if (actor == kChestSmall || actor == kChestBig) return Kind::chest;
    if (actor == kPot) return Kind::pot;
    return Kind::none;
}

std::string_view KindName(Kind kind) {
    switch (kind) {
    case Kind::chest: return "chest";
    case Kind::pot: return "pot";
    case Kind::torch: return "torch";
    case Kind::pickup: return "pickup";
    case Kind::none: break;
    }
    return "none";
}

bool PropsAllowed(std::span<const std::uint8_t> me_versions) {
    return std::all_of(me_versions.begin(), me_versions.end(),
                       [](std::uint8_t v) { return v >= kPropsMeVersion; });
}

float Flat(const Point& a, const Point& b) {
    const float dx = a[0] - b[0];
    const float dz = a[2] - b[2];
    return std::sqrt(dx * dx + dz * dz);
}

bool OnFloor(const Point& at, std::span<const Marker> floor) {
    return floor.empty() || std::any_of(floor.begin(), floor.end(), [&](const Marker& m) {
               return Flat(m.at, at) <= kFloorNearM && std::abs(m.at[1] - at[1]) <= kFloorOffM;
           });
}

bool Places::Free(const Point& at, float radius) const {
    return std::none_of(taken_.begin(), taken_.end(),
                        [&](const Taken& t) { return Flat(t.point, at) < std::max(t.radius, radius); });
}

bool Places::Claim(const Taken& t) {
    if (!Free(t.point, t.radius)) {
        return false;
    }
    taken_.push_back(t);
    return true;
}

std::optional<Point> Places::Snap(const Point& at, std::span<const Marker> floor) const {
    if (Free(at)) {
        return at;
    }
    std::optional<Point> best;
    float best_m = kSnapM;
    for (const Marker& m : floor) {
        const float d = Flat(m.at, at);
        if (d <= best_m && std::abs(m.at[1] - at[1]) <= kSnapM && Free(m.at)) {
            best = m.at;
            best_m = d;
        }
    }
    return best;
}

void KeepEnemiesOff(std::vector<Marker>& candidates, std::size_t& table, std::span<const Taken> taken) {
    if (taken.empty()) {
        return;
    }
    std::vector<Marker> kept;
    kept.reserve(candidates.size());
    std::size_t kept_table = 0;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const bool on_prop = std::any_of(taken.begin(), taken.end(), [&](const Taken& t) {
            return Flat(t.point, candidates[i].at) < kEnemyOffM;
        });
        if (!on_prop) {
            kept.push_back(candidates[i]);
            kept_table += i < table ? 1 : 0;
        }
    }
    candidates = std::move(kept);
    table = kept_table;
}

std::optional<Point> OutOfView(std::span<const Marker> floor, const Point& link, float fx, float fz) {
    std::optional<Point> best;
    float best_m = -1.0f;
    bool best_unseen = false;
    for (const Marker& m : floor) {
        const float d = Flat(m.at, link);
        const float along = d > 1e-3f ? ((m.at[0] - link[0]) * fx + (m.at[2] - link[2]) * fz) / d : 1.0f;
        const bool unseen = d > kViewM || along < kViewConeCos;
        if ((unseen && !best_unseen) || (unseen == best_unseen && d > best_m)) {
            best = m.at;
            best_m = d;
            best_unseen = unseen;
        }
    }
    return best;
}

std::size_t CapOf(Kind kind) {
    switch (kind) {
    case Kind::torch: return 3;
    case Kind::chest: return 1;
    case Kind::pot: return 8;
    case Kind::pickup: return 4;  // one for each player of this game (split screen)
    case Kind::none: break;
    }
    return 0;
}

std::uint64_t List::Make(Kind kind, Mode mode, std::string_view actor, const Point& at, std::uint64_t now_ms,
                         bool extra) {
    if (actor.empty() || (kind != Kind::pickup && KindOfActor(actor) != kind) || CapOf(kind) == 0 ||
        (!extra && Count(kind) >= CapOf(kind))) {
        return 0;
    }
    // A torch and a pickup are never told to the others.
    if (mode == Mode::shared && kind != Kind::chest && kind != Kind::pot) {
        return 0;
    }
    Prop p;
    p.key = ++next_key_;
    p.kind = kind;
    p.mode = mode;
    p.actor = std::string(actor);
    p.at = at;
    p.asked_ms = now_ms;
    p.extra = extra;
    props_.push_back(std::move(p));
    return next_key_;
}

std::vector<Prop> List::Rested(const std::function<std::optional<Point>(std::uint64_t)>& place,
                               const std::function<bool(std::uint64_t)>& hurry, bool held, std::uint64_t now_ms) {
    std::vector<Prop> out;
    for (Prop& p : props_) {
        if (p.mode != Mode::shared || p.told || p.address == 0 || p.deleting) {
            continue;
        }
        // (a chest is put where it stands, it does not fall)
        bool ready = p.kind != Kind::pot || !place || (hurry && hurry(p.address));
        if (!ready) {
            const auto at = p.seen ? place(p.address) : std::nullopt;
            if (!at) {
                continue;
            }
            const std::uint64_t now = now_ms == 0 ? 1 : now_ms;
            const bool moved = Flat(*at, p.rest) > kRestM || std::abs((*at)[1] - p.rest[1]) > kRestM;
            if (held || p.rest_ms == 0 || moved) {
                p.rest = *at;
                p.rest_ms = now;
            }
            if (held || p.moving_ms == 0) {
                p.moving_ms = now;
            }
            ready = now - p.rest_ms >= kRestMs || now - p.moving_ms >= kRestMaxMs;
        }
        if (ready) {
            p.told = true;
            out.push_back(p);
        }
    }
    return out;
}

bool List::Delete(std::uint64_t key) {
    for (Prop& p : props_) {
        if (p.key == key) {
            p.deleting = true;
            p.lit = false;
            return true;
        }
    }
    return false;
}

void List::DeleteAll() {
    for (Prop& p : props_) {
        p.deleting = true;
        p.lit = false;
    }
}

bool List::Scene(std::string_view scene) {
    if (scene == scene_) {
        return false;
    }
    scene_ = std::string(scene);
    const bool had = !props_.empty();
    Reset();
    return had;
}

std::size_t List::Loaded(const std::function<bool(const Prop&)>& still) {
    return std::erase_if(props_, [&](const Prop& p) { return p.address == 0 || !still(p); });
}

std::vector<Prop> List::Bind(const std::map<std::uint64_t, std::uint64_t>& live) {
    std::vector<Prop> out;
    for (Prop& p : props_) {
        const auto it = live.find(p.key);
        if (p.address != 0 || it == live.end() || it->second == 0) {
            continue;
        }
        p.address = it->second;
        events_.push_back({Event::What::bound, p});
        out.push_back(p);
    }
    return out;
}

void List::Keep(const std::set<std::uint64_t>& actors, bool held, std::uint64_t now_ms) {
    std::erase_if(props_, [&](Prop& p) {
        if (p.address == 0) {
            if (held) {
                p.asked_ms = now_ms;  // (the wait counts the world's time)
            }
            if (p.deleting || now_ms - p.asked_ms >= kBindWaitMs) {
                // (off the list: the director deletes one it still makes)
                events_.push_back({p.deleting ? Event::What::deleted : Event::What::refused, p});
                return true;
            }
            return false;
        }
        if (actors.contains(p.address)) {
            p.seen = true;
            p.missed = 0;
            return false;
        }
        if (!p.seen && held) {
            return false;
        }
        if (++p.missed < kMissedWalks) {
            return false;
        }
        events_.push_back({p.deleting ? Event::What::deleted : Event::What::gone, p});
        return true;
    });
}

std::vector<std::uint64_t> List::TakeDeletes(std::uint64_t now_ms) {
    std::vector<std::uint64_t> out;
    for (Prop& p : props_) {
        // (not before a walk showed it: the director still has it as the one it just made)
        if (p.deleting && p.seen && (p.delete_ms == 0 || now_ms - p.delete_ms >= kDeleteAgainMs)) {
            p.delete_ms = now_ms == 0 ? 1 : now_ms;
            out.push_back(p.address);
        }
    }
    return out;
}

bool List::Waits(std::string_view actor) const {
    return std::any_of(props_.begin(), props_.end(),
                       [&](const Prop& p) { return p.address == 0 && p.actor == actor; });
}

const Prop* List::Find(std::uint64_t key) const {
    const auto it = std::find_if(props_.begin(), props_.end(), [&](const Prop& p) { return p.key == key; });
    return key == 0 || it == props_.end() ? nullptr : &*it;
}

const Prop* List::At(std::uint64_t address) const {
    const auto it =
        std::find_if(props_.begin(), props_.end(), [&](const Prop& p) { return p.address == address; });
    return address == 0 || it == props_.end() ? nullptr : &*it;
}

bool List::Light(std::uint64_t key, bool on) {
    for (Prop& p : props_) {
        if (p.key == key && p.kind == Kind::torch && !p.deleting) {
            p.lit = on;
            return true;
        }
    }
    return false;
}

std::size_t List::Count(Kind kind) const {
    return static_cast<std::size_t>(std::count_if(props_.begin(), props_.end(), [&](const Prop& p) {
        return p.kind == kind && !p.extra && !p.deleting;
    }));
}

}  // namespace CoopRogueProp
