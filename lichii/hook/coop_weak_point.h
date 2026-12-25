// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-boss-weak-points-all-players-0153, phases 1 and 2: the boss's OWNER judges what another player's bomb or shot
// does to its weak point. A boss copy is a pose: its weak point is the owner's AI, so a hit first made on the copy is
// lost. Pure rules and two small boards between the two walks (coop_objects.cpp, coop_spawn.cpp); no emulator code,
// tested in tests/lichii/weak_point_test.cpp. Nothing here runs without another player's bomb or shot.
//
// - Bombs (LICHII_COOP_BOSS_BOMB_TAKE=0: off): while OUR King Dodongo inhales, another player's bomb in front of his
//   mouth is taken with the bomb hand-over a lift uses (coop_bomb_share.h, BOMB_TAKE). His own inhale node
//   (ExecuteDodongoVacuumBomb) pulls bombs; the copy was put back at its thrower's place every frame. Outside the
//   inhale nothing is taken.
// - Shots (LICHII_COOP_BOSS_SHOT_JUDGE=0: off): another player's shot that ended as a hit at OUR boss's weak bone gives
//   our game's damage step one hit of that shot's kind there. Our game decides: shut = guarded, open = its stun.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/protocol/messages/modes.hpp"
#include "coop_hit_replay.h"
#include "coop_projectiles.h"

namespace CoopWeakPoint {

using Vec3 = coop::protocol::Vec3;

inline bool Finite(const Vec3& v) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }
inline float Apart(const Vec3& a, const Vec3& b) {
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

// ---- bombs

// The boss that eats bombs, and whether his slot 0 says he sucks them in ('Inhale_Start', 'Inhale', 'Inhale_Loop').
inline bool EatsBombs(std::string_view actor) { return actor == "Enemy_DungeonBoss_Dodongo"; }
inline bool Inhales(std::string_view animation) {
    return animation.starts_with("Inhale") && !animation.starts_with("Inhale_End");
}

struct Mouth {
    Vec3 at{};       // the boss's place (his feet)
    Vec3 forward{};  // where he faces
};

// A bomb is taken only in front of him: this near, at most ~50 degrees off his facing, about his own height.
inline constexpr float kMouthReachM = 10.0f;
inline constexpr float kMouthCos = 0.64f;
inline constexpr float kMouthLowM = -2.0f;
inline constexpr float kMouthHighM = 6.0f;
inline bool InFront(const Mouth& m, const Vec3& bomb) {
    if (!Finite(m.at) || !Finite(m.forward) || !Finite(bomb)) {
        return false;
    }
    const float x = bomb[0] - m.at[0], up = bomb[1] - m.at[1], z = bomb[2] - m.at[2];
    const float far = std::hypot(x, z), turn = std::hypot(m.forward[0], m.forward[2]);
    if (far > kMouthReachM || up < kMouthLowM || up > kMouthHighM || turn < 0.1f) {
        return false;
    }
    return far < 0.5f || (x * m.forward[0] + z * m.forward[2]) >= kMouthCos * far * turn;
}

// A bomb taken for his mouth is ours in the air. Before it is asked for its flight was seen this long, so that the speed
// it goes on with is measured over several of its owner's samples and not from the hands' last move.
inline constexpr std::uint64_t kFlightSeenUs = 60'000;
// The fuse sent with a bomb is its owner's guess (CoopProjectiles::FuseClock: how long its earlier bombs lasted, 2.67 s
// in one game and 9.30 s in the other of one session), so a bomb taken in flight has at least this left: the time to
// reach him. Eaten, it is gone before.
inline constexpr std::uint64_t kMouthFuseUs = 2'000'000;
// A speed a thrown bomb has: under it the bomb lies still, over it the measure is no throw.
inline bool FlightSpeed(const Vec3& v) {
    const float speed = std::hypot(v[0], v[1], v[2]);
    return std::isfinite(speed) && speed >= 0.5f && speed <= 40.0f;
}

// Our own inhaling boss, noted by the objects walk (nullopt: none), read by the spawn walk while fresh. One clock:
// CoopEvery::NowUs on both sides.
class MouthBoard {
public:
    static constexpr std::uint64_t kFreshUs = 200'000;
    void Note(std::optional<Mouth> mouth, std::uint64_t now_us) {
        std::lock_guard lock(mutex_);
        mouth_ = std::move(mouth);
        at_us_ = now_us;
    }
    std::optional<Mouth> Now(std::uint64_t now_us) const {
        std::lock_guard lock(mutex_);
        return mouth_ && now_us >= at_us_ && now_us - at_us_ <= kFreshUs ? mouth_ : std::nullopt;
    }

private:
    mutable std::mutex mutex_;
    std::optional<Mouth> mouth_;
    std::uint64_t at_us_ = 0;
};
inline MouthBoard& TheMouth() {
    static MouthBoard board;
    return board;
}

// ---- his bomb slot (fix-king-dodongo-bomb-eaten-0152)
//
// Read from the game's code (main dump, capstone). His inhale's node ExecuteDodongoVacuumBomb (run main+0x268efa0)
// pulls a body in his 'GeneralSensor' only when its actor has the tag Bomb, is not bound (bit 6 of its +0x276) AND is
// the actor of his own Target slot 5: [[boss+0x270]+0x418]+0x618, kind +0x742 == 2, compared by main+0x30612e0 (the
// slot's id at its +0xd8 against the actor's +0x458). Only then is
// DodongoCommon_IsVacuumBomb set. Slot 5 is filled by his brain's DungeonBossDodongo.PerceptionSetTargetBomb alone, whose filter wants "player interacted"
// (QueryPerceptionFilterConditionIsPlayerInteracted, main+0x2a98b30: bit 14 of the perceived actor's flags), which a
// bomb our Link pulled out has. A bomb taken from another player was made by our game and never in our Link's hands:
// his brain does not pick it, his inhale does not pull it and it falls against him (rc run 5e18df442: 0 of 6 eaten,
// IsVacuumBomb 0, a hit record by Item_Bomb). His eating (ExecuteDodongoCommonBombEatCheck, main+0x268e770) asks for
// no target, so only the pull is missing.
// So a bomb taken for his mouth is put in slot 5 as his brain would have, with the game's own ActorLink::Set and
// SetTargetInfo (CoopBossAim::Refiller, slot 0's refill). His brain keeps a target it did not find itself while that
// is alive (brain root: TargetNotFound -> QueryIsTargetAlive), and a pick of its own is never written over.
// LICHII_COOP_BOSS_BOMB_TARGET=0: nothing is written; the lines stay.
inline constexpr std::size_t kBombSlot = 5;
inline constexpr std::uint64_t kTargetSlots = 0x28;      // CoopBossWatch::aim_addr::kSlots
inline constexpr std::uint64_t kTargetSlotSize = 0x130;  // ... kSlotSize
inline constexpr std::uint64_t BombSlotAt(std::uint64_t target_component) {
    return target_component + kTargetSlots + kBombSlot * kTargetSlotSize;
}

// A bomb taken for his mouth: its actor here, its id, and whether the hand-over is done (ours) or still asked for.
struct MouthBomb {
    std::uint64_t actor = 0;
    std::uint64_t id = 0;
    bool ours = false;
    bool operator==(const MouthBomb&) const = default;
};

// The bombs taken for his mouth, noted by the spawn walk, read by the boss frame while fresh (CoopEvery::NowUs).
class MouthBombs {
public:
    static constexpr std::uint64_t kFreshUs = 200'000;
    void Note(std::vector<MouthBomb> bombs, std::uint64_t now_us) {
        std::lock_guard lock(mutex_);
        bombs_ = std::move(bombs);
        at_us_ = now_us;
    }
    std::vector<MouthBomb> Now(std::uint64_t now_us) const {
        std::lock_guard lock(mutex_);
        return now_us >= at_us_ && now_us - at_us_ <= kFreshUs ? bombs_ : std::vector<MouthBomb>{};
    }

private:
    mutable std::mutex mutex_;
    std::vector<MouthBomb> bombs_;
    std::uint64_t at_us_ = 0;
};
inline MouthBombs& TheMouthBombs() {
    static MouthBombs board;
    return board;
}

// The bomb to put in his bomb slot: none while the slot names a live actor (his own pick, or ours already there);
// else a bomb that is ours before one still asked for.
inline std::optional<MouthBomb> PickForSlot(std::uint64_t slot_actor, const std::vector<MouthBomb>& bombs) {
    if (slot_actor != 0) {
        return std::nullopt;
    }
    std::optional<MouthBomb> pick;
    for (const MouthBomb& b : bombs) {
        if (b.actor != 0 && (!pick || (b.ours && !pick->ours))) {
            pick = b;
        }
    }
    return pick;
}

// An ask runs for a few frames: whether his brain put another live actor in the slot meanwhile. The ask is then dropped.
inline constexpr bool SlotIsHis(std::uint64_t slot_actor, std::uint64_t asked_actor) {
    return slot_actor != 0 && slot_actor != asked_actor;
}

// What his bomb slot holds, said when it changes (capped): one more game run shows whose pick it is.
class BombSlotLog {
public:
    static constexpr std::size_t kLines = 80;
    std::optional<std::string> Step(std::uint8_t kind, std::uint64_t slot_actor, const std::vector<MouthBomb>& bombs) {
        if (said_ && kind == kind_ && slot_actor == actor_) {
            return std::nullopt;
        }
        said_ = true;
        kind_ = kind;
        actor_ = slot_actor;
        if (lines_ >= kLines) {
            return std::nullopt;
        }
        ++lines_;
        char text[160];
        std::string what = "no live actor";
        if (slot_actor != 0) {
            std::snprintf(text, sizeof text, "his brain's own pick (actor 0x%llx)",
                          static_cast<unsigned long long>(slot_actor));
            what = text;
            for (const MouthBomb& b : bombs) {
                if (b.actor == slot_actor) {
                    std::snprintf(text, sizeof text, "the taken bomb #0x%llx (%s)",
                                  static_cast<unsigned long long>(b.id), b.ours ? "ours" : "asked for");
                    what = text;
                }
            }
        }
        return "his bomb slot (Target slot 5): kind " + std::to_string(kind) + ", " + what;
    }

private:
    bool said_ = false;
    std::uint8_t kind_ = 0;
    std::uint64_t actor_ = 0;
    std::size_t lines_ = 0;
};

// ---- shots

// Another player's shot that ended as a hit, told once per shot by the spawn sync.
struct ShotEnd {
    coop::protocol::ObjectId id{};
    std::uint8_t player = 0;
    CoopProjectiles::Kind kind = CoopProjectiles::Kind::seed;
    Vec3 at{};
    std::optional<Vec3> way = std::nullopt;  // where it flew (a unit vector), when known
};

class ShotEnds {
public:
    static constexpr std::size_t kKeep = 64;
    void Add(const ShotEnd& end) {
        std::lock_guard lock(mutex_);
        if (ends_.size() < kKeep) {
            ends_.push_back(end);
        }
    }
    std::vector<ShotEnd> Take() {
        std::lock_guard lock(mutex_);
        return std::exchange(ends_, {});
    }

private:
    std::mutex mutex_;
    std::vector<ShotEnd> ends_;
};
inline ShotEnds& TheShotEnds() {
    static ShotEnds ends;
    return ends;
}

inline std::optional<Vec3> Unit(const Vec3& v) {
    const float n = std::hypot(v[0], v[1], v[2]);
    if (!std::isfinite(n) || n < 0.5f) {
        return std::nullopt;  // (slower than half a metre a second: no direction)
    }
    return Vec3{v[0] / n, v[1] / n, v[2] / n};
}

// The bone the game checks a hit against (Life/DamageParameters HeadshotDamageParameters: Gohma's 'Eyelid_Down', check
// radius 1.0, hit radius 0.5); empty: no such boss here (phase 3 adds the others).
inline std::string_view WeakBone(std::string_view actor) {
    return actor == "Enemy_DungeonBoss_Gohma" ? std::string_view("Eyelid_Down") : std::string_view();
}
inline constexpr float kWeakReachM = 1.5f;  // the check radius and the hit radius

// The game's own hit record of a shot kind (words from +0x250 and the strength word), as logged from the game; none: that
// kind is not judged.
// Words are the game's own, logged by "coop: weak point: hit record on" (phase 0): never guessed.
inline std::optional<CoopHitReplay::Record> RecordOf(CoopProjectiles::Kind kind) {
    (void)kind;
    return std::nullopt;  // (no kind logged yet)
}

// Where our boss's weak bone was, for the shots of players who saw it a moment ago.
class BoneTrack {
public:
    static constexpr std::uint64_t kKeepUs = 1'500'000;
    void Note(const Vec3& at, std::uint64_t now_us) {
        if (!points_.empty() && now_us < points_.back().first) {
            points_.clear();
        }
        points_.emplace_back(now_us, at);
        while (points_.size() > 1 && now_us - points_.front().first > kKeepUs) {
            points_.pop_front();
        }
    }
    struct Match {
        Vec3 at{};         // the shot's place moved by the bone's own travel since then
        float off = 0.0f;  // how far from the bone it landed
        std::uint64_t ago_us = 0;
    };
    // A shot that ended at `shot`, against the bone's places of the last `window_us`: the nearest within kWeakReachM.
    std::optional<Match> Hit(const Vec3& shot, std::uint64_t now_us, std::uint64_t window_us) const {
        std::optional<Match> best;
        if (points_.empty() || !Finite(shot) || now_us - points_.back().first > kFreshUs) {
            return best;
        }
        const Vec3& now = points_.back().second;
        for (const auto& [t, p] : points_) {
            if (now_us - t > window_us) {
                continue;
            }
            const float off = Apart(shot, p);
            if (off <= kWeakReachM && (!best || off < best->off)) {
                best = Match{{shot[0] + now[0] - p[0], shot[1] + now[1] - p[1], shot[2] + now[2] - p[2]}, off,
                             now_us - t};
            }
        }
        return best;
    }
    void Clear() { points_.clear(); }

private:
    static constexpr std::uint64_t kFreshUs = 200'000;
    std::deque<std::pair<std::uint64_t, Vec3>> points_;
};

// One hit, not two: a player's DAMAGE with no life within this of a judged shot of theirs on the same boss is that shot.
inline constexpr std::uint64_t kSameHitUs = 400'000;
inline bool SameHit(std::uint64_t a_us, std::uint64_t b_us) {
    return a_us != 0 && b_us != 0 && (a_us > b_us ? a_us - b_us : b_us - a_us) <= kSameHitUs;
}

// A fallback key's text: on unless "0" or "off".
inline bool KeyOn(const char* text) {
    const std::string_view t = text != nullptr ? std::string_view(text) : std::string_view();
    return t != "0" && t != "off";
}

} // namespace CoopWeakPoint
