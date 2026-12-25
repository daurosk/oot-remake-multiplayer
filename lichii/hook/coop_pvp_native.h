// SPDX-License-Identifier: GPL-3.0-or-later
//
// PvP on real bodies (native puppets phase 4, docs/native-puppets.md section
// 5): the rules, with no game code in them. The attacker's game finds a hit on
// another player's copy with the game's own collision and sends PVP_STRIKE;
// the victim's game decides here whether its real Link takes it (5.6), then
// hands it to the game's own hit path (A, the sensor path, or B, the life
// replay behind a guard check) and answers PVP_RESULT.
//
// - Which copy actor: the plain CoopPuppet_* while PvP is off, the _Pvp one
//   only while PvP is on and both games are PVP_NATIVE with a pvp pack (5.0).
//   A copy that is lifted or holding a bomb is not re-made until that ends.
// - Which hit records are ours to send: our Link's, or a shot or blast our
//   game made (5.4). An enemy's hit on a copy never is.
// - The victim's checks: seq (newer per attacker, forgotten when the attacker
//   leaves, so one who comes back starts again), kept off, time, the victim's
//   own place ring, the attacker's place ring and reach by source.
// - Path B only: the amount from the victim's own tables and the mercy time.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <utility>
#include <vector>
#include <string>
#include <string_view>

#include "coop/protocol/messages/player.hpp"
#include "coop/protocol/messages/modes.hpp"
#include "coop/protocol/scene_place.hpp"
#include "coop_hit_taken.h"  // CopyHitWatch: StepLook, MovesSince
#include "coop_pvp.h"

namespace CoopPvpNative {

namespace proto = coop::protocol;
using Vec3 = proto::Vec3;

// --- Which copy actor the mode asks for (5.0) ---

enum class CopyActor : std::uint8_t { plain, pvp };

struct CopyMode {
    bool pvp_on = false;       // PVP_MODE, the session's value
    bool glue_on = false;      // LICHII_COOP_PVP_NATIVE=1 in our game
    bool pack_pvp = false;     // the pack's manifest says "pvp": true
    bool peer_native = false;  // the copy's player said PVP_NATIVE 1
    // The copy's player is up (CoopDbno::StateOfPlayer: not downed, out or spectating). docs/native-puppets.md
    // 5.1: nobody locks on to, or hits, a downed player; their copy is the plain one until they are up again
    // (the game's own re-make, as a PvP mode change), so Z, aim assist and every sensor let go of it.
    bool peer_up = true;
};

// The _Pvp copy only when everything says so; else the plain one (no sensor,
// no Life, no attention sender: nothing to lock on to or hit).
inline CopyActor WantedCopy(const CopyMode& m) {
    return m.pvp_on && m.glue_on && m.pack_pvp && m.peer_native && m.peer_up ? CopyActor::pvp : CopyActor::plain;
}

// Whether a copy of `have` is re-made now. A copy that is lifted (phase 3) or
// holding a bomb (phase 2) keeps its actor until the lift or hold ends: the
// re-make would drop the carried player or bomb (review LOW note 2). The
// director asks again every frame, so the change lands the frame it ends.
inline bool RemakeNow(CopyActor have, CopyActor want, bool lifted_or_holding) {
    return have != want && !lifted_or_holding;
}

// The _Pvp copy's actor beside a puppet's (tools/puppet_pack/build.py pvp_name) or a native copy's
// (CoopNative_<Age>_Pvp, native_copy.py, rc17: PvP is on by default and the native Link is the default copy).
// Only the pack's own puppets and native copies have one: any other actor (a test actor, the game's own
// Player_<Age>) is left as it is. A native one is asked for only when the pack has both (Planner::NativeKept).
inline constexpr std::string_view kPvpSuffix = "_Pvp";

inline bool IsPvpActor(std::string_view actor) {
    return actor.size() > kPvpSuffix.size() && actor.substr(actor.size() - kPvpSuffix.size()) == kPvpSuffix;
}

inline std::string PvpActor(std::string_view actor) {
    if ((actor.substr(0, 11) != "CoopPuppet_" && actor.substr(0, 11) != "CoopNative_") || IsPvpActor(actor)) {
        return std::string(actor);
    }
    return std::string(actor) + std::string(kPvpSuffix);
}

// Whether `a` and `b` are one puppet, one of them its _Pvp copy (a mode change, not a new look).
inline bool OnlyPvpDiffers(std::string_view a, std::string_view b) {
    return a != b && (PvpActor(a) == b || PvpActor(b) == a);
}

// Row 445 (owner 0.13.1: a player who died went invisible for about a second on the other screen): a downed or
// revived player's copy changes only its PvP mode (OnlyPvpDiffers). Deleting it and creating the other actor left
// no copy drawn from the delete until the new one was spawned and shown (owner log 12-03: "P2 is down" -> "P2
// deleted (state 7)" -> "CoopPuppet_Child_Red_Carry spawned after 101 ms", and back on "P2 is up"). So a live puppet
// or look donor (not a real Player: its donor stands in while it is re-made) keeps its actor drawn while the wanted
// one is made hidden and swapped in on one frame (Director::FreshCopies, row 408), unless it is lifted or holding
// (RemakeNow's hold) or that swap already gave up.
inline bool KindSwapNow(bool only_pvp_differs, bool live_same_scene, bool real_player, bool lifted_or_holding,
                        bool gave_up) {
    return only_pvp_differs && live_same_scene && !real_player && !lifted_or_holding && !gave_up;
}
// A spare that is not live, parked and dressed in time (its create refused or lost) gives the swap up: the copy is
// then re-made the old way, so it never stays in the wrong mode (a downed player still hittable). ~5 s at 60 fps.
inline constexpr std::uint32_t kKindSwapMaxFrames = 300;
inline bool KindSwapGivesUp(std::uint32_t frames) { return frames >= kKindSwapMaxFrames; }

// The pack's manifest says "pvp": true (build.py --puppet-pvp). Each actor's own "pvp" entry is an object,
// never true, so every "pvp" key is looked at.
inline bool PackHasPvp(std::string_view manifest) {
    constexpr std::string_view key = "\"pvp\"";
    for (auto at = manifest.find(key); at != std::string_view::npos; at = manifest.find(key, at + 1)) {
        const auto v = manifest.find_first_not_of(" \t\r\n:", at + key.size());
        if (v != std::string_view::npos && manifest.substr(v, 4) == "true") return true;
    }
    return false;
}

// Our game makes PVP_NATIVE 1 only with the glue on and a pvp pack.
inline bool SayNative(bool glue_on, bool pack_pvp) { return glue_on && pack_pvp; }

// fix-false-lost-lines-0143 (row 990): a step whose client is not connected (connecting, reconnecting, leaving) sends
// nothing and is no refusal: Client::send says false for it as for a message the codec's client rules refuse, and
// only that one is a problem line. One plain line per not-connected spell: Note is true on its first step, a
// connected step ends the spell.
struct OfflineSpell {
    bool in = false;
    bool Note(bool connected) {
        if (connected) {
            in = false;
            return false;
        }
        return !std::exchange(in, true);
    }
};

// --- Which hit records are ours to send (5.4) ---

struct RecordFrom {
    bool our_link = false;                 // the record's attacker is our real Link
    std::optional<proto::ObjectId> made;   // else: the shot's or blast's object, if our spawn sync has it
    bool blast = false;                    // that object is a bomb's or a bombchu's blast
    bool cast = false;                     // else: our Link's cast field (Din's Fire's dome, CoopSpawn::CastFieldKey)
    // design-pvp-nut-stun: the record is our nut's flash on the copy (IsNutFlash; our Link named as its attacker, fact
    // 7): sent as a shot with amount 0 naming our newest nut (`made`, OwnShots::NewestOf, fact 16), the victim's stun.
    bool stun = false;
    // (design-form-attack A3m: our enemy form's hit on a copy is no strike any more: the victim's game shows our form
    // as its Foe copy, whose swing is the enemy's own hit on their Link. coop_objects.cpp only shows and logs it.)
};

// design-pvp-nut-stun fact 6: a Deku Nut's flash on a `_Pvp` copy. Its record's kind words (+0x250 / +0x254,
// CoopHitReplay::kRecKind) are 00000009 40000001 and the game counts 0 for it (the nut's AttackParam BaseAttackPower
// 0): all 6 nut hits of the owner's owner-0140b play, P 26357, 26944, 26986, 27019, 27068, 27093 ("U2 record of our
// hit on P1's copy (id .., +0x228 0): .. 00000001 00000009 40000001 00000014 .."); no other record of that play
// (sword, bow, boomerang, slingshot, spin: P 11505, 11643, 11930, 12426, 25628) has these words. N2: an adult's nut
// is assumed the same (one Item_DekuNut actor and one AttackParam row for both ages).
inline constexpr std::uint32_t kNutFlashKind0 = 0x00000009;
inline constexpr std::uint32_t kNutFlashKind1 = 0x40000001;
inline bool IsNutFlashWords(std::uint32_t kind0, std::uint32_t kind1) {
    return kind0 == kNutFlashKind0 && kind1 == kNutFlashKind1;
}
inline bool IsNutFlash(std::uint32_t kind0, std::uint32_t kind1, std::int32_t amount) {
    return IsNutFlashWords(kind0, kind1) && amount == 0;
}

// design-pvp-nut-stun phase 4 (sweep item 19): the other stun sources. The boomerang's record on a `_Pvp` copy has
// the kind words 00000001 00000100 and the game counts 1 for it (Item_Boomerang AttackParam BaseAttackPower 1):
// P 11643 ("U2 record .. +0x228 1): .. 00000001 00000001 00000100 00000014"), the only one of the 22 records of that
// play with these words (review-0140-f section 3; N6: one record, every table hit is logged by name). It keeps its
// damage exactly as today (a shot naming our boomerang: NameOurShot) and the victim ALSO starts the stun round from the taken strike's
// words (StunAfterHit). The hookshot's tip has no words in any log: it is recognised from the code path (HookRuleOf),
// never from a word pair.
inline constexpr std::uint32_t kBoomerangKind0 = 0x00000001;
inline constexpr std::uint32_t kBoomerangKind1 = 0x00000100;
enum class StunKind : std::uint8_t { none, nut, boomerang };
inline StunKind StunKindOf(std::uint32_t kind0, std::uint32_t kind1) {
    if (IsNutFlashWords(kind0, kind1)) return StunKind::nut;
    if (kind0 == kBoomerangKind0 && kind1 == kBoomerangKind1) return StunKind::boomerang;
    return StunKind::none;
}
inline const char* StunKindName(StunKind k) {
    switch (k) {
    case StunKind::none: return "none";
    case StunKind::nut: return "nut";
    case StunKind::boomerang: return "boomerang";
    }
    return "?";
}

// Phase 4, the thrower's hook rule (design 4.4, fact 22). (A) the record's attacker is our own hook actor (an own
// shot of cause hookshot): the existing shot path sends it naming the hook; counted 0 it is a stun. (B) the attacker
// is our Link, the game counted 0, the kind is not the nut's and our own hook is OUT (an own shot of cause hookshot
// noted within kHookOutUs: Link cannot swing a sword while the tip flies): sent as shot / 0 naming that hook. Anything
// else (a count above 0, no made id) is sent exactly as today; not a hook at all: not_hook (no log line).
inline constexpr std::uint64_t kHookOutUs = 100'000;  // our rule: three frames at 30 fps (own shots noted every 33 ms)
struct HookHit {
    bool attacker_our_hook = false;  // (A)
    bool our_link = false;           // the record names our Link (not already the nut's stun)
    std::int32_t counted = 0;        // the game's count (+0x228)
    bool nut_kind = false;           // the nut flash's words
    bool hook_out = false;           // (B) an own hook noted within kHookOutUs
    bool hook_made = false;          // that hook (A: the attacker, B: the one out) names a made object
};
enum class HookRule : std::uint8_t { not_hook, stun, today };

// F2 (design appendix): a hook's stun has no words in PVP_RESULT, so the thrower remembers the hook stuns it sent
// (a shot of cause hookshot, amount 0: rule A or B) and starts the look on its own copy of the victim when that
// strike's result says taken / amount 0. Third games see the frozen pose only.
class HookStunsSent {
public:
    static constexpr std::size_t kKept = 16;
    void Sent(std::uint8_t victim, std::uint32_t seq) {
        if (sent_.size() >= kKept) sent_.erase(sent_.begin());
        sent_.push_back({victim, seq});
    }
    // A result for one of ours: true once when it is one of our hook stuns, taken with 0 (then forgotten).
    bool Taken(const proto::PvpResult& r, std::uint8_t self) {
        if (self == 0 || r.attacker != self) return false;
        for (auto it = sent_.begin(); it != sent_.end(); ++it) {
            if (it->first == r.player_number && it->second == r.seq) {
                sent_.erase(it);
                return r.outcome == proto::PvpOutcome::taken && r.amount == 0;
            }
        }
        return false;
    }
    void Clear() { sent_.clear(); }

private:
    std::vector<std::pair<std::uint8_t, std::uint32_t>> sent_;
};
inline HookRule HookRuleOf(const HookHit& h) {
    if (h.attacker_our_hook) return h.counted == 0 && h.hook_made ? HookRule::stun : HookRule::today;
    if (h.our_link && h.hook_out) {
        return h.counted == 0 && !h.nut_kind && h.hook_made ? HookRule::stun : HookRule::today;
    }
    return HookRule::not_hook;
}

// The strike's source, or nothing when the record is not ours (an enemy's,
// another player's shot, an object of no one). Every item that can hit a
// player is one of these (gap 8, reports/pvp-study.md): the sword, the
// stick, the hammer and the body (our Link); arrows of every element, seeds,
// nuts, the boomerang and the hookshot's tip (a shot: a made object); bombs
// and bombchus (a blast: a made object); Din's Fire (a cast: `other`, no
// object, the victim checks that the attacker cast one: CastWatch).
// Our Link with a made object of ours is our shot too: the game names our Link, not the shot, as the attacker of an
// arrow's, a seed's and the boomerang's hit (rca-frost-real-hit-0144 cause 1), so the walk names it (NameOurShot).
inline std::optional<proto::PvpSource> StrikeSource(const RecordFrom& r, std::uint8_t self) {
    if (r.stun) {
        // design-pvp-nut-stun: our nut's flash is a shot naming our nut (the codec's rule: a shot names its made
        // object); none known: no strike at all (never a sword strike: that took a quarter heart, fact 9).
        if (r.our_link && r.made && r.made->kind == proto::ObjectKind::made && self != 0 && r.made->maker == self) {
            return proto::PvpSource::shot;
        }
        return std::nullopt;
    }
    const bool ours = r.made && r.made->kind == proto::ObjectKind::made && self != 0 && r.made->maker == self;
    if (r.our_link) return ours ? proto::PvpSource::shot : proto::PvpSource::sword;
    if (ours) {
        return r.blast ? proto::PvpSource::blast : proto::PvpSource::shot;
    }
    if (r.cast && !r.made && self != 0) return proto::PvpSource::other;
    return std::nullopt;
}

// --- Time (5.6, gap 9) ---

// How old a strike's `seen_us` may be when it reaches the victim. What passes between the two is: the victim's
// sample going to the attacker (one trip: both games' way to the server), the attacker's display delay for that
// copy (presence's show delay, 100 ms or more), and the strike coming back (one trip).
// - 350 ms (the first value) answered `late` to every strike from two games at 150 ms pings or more.
// - 550 ms (row 309) covered both games at 200 ms ping (200 + 100 + 200 + 50) and nothing past it: a hit the
//   attacker saw land was refused for anyone on a 250 ms+ line, or on Wi-Fi jitter (gap 9: "my hit didn't count").
// - 1 s now. It is the rewind bound of Valve's Source engine lag compensation (sv_maxunlag, default 1.0 s,
//   "Source Multiplayer Networking", developer.valvesoftware.com), the long-standing bound that a shooter's
//   view is honoured up to and no further. Ours: both games at 400 ms ping is 400 + 100 + 400 = 900 ms, plus
//   100 ms for jitter and a frame on each side. We keep a time bound so a strike held back by a stalled game
//   or a replay from
//   seconds ago is still refused (a bound against abuse, not a lag tax). The rings below keep places for
//   longer than this, so a strike near the bound still finds where both players were.
inline constexpr std::uint64_t kStrikeLateUs = 1'000'000;

// --- Rings of places (5.6) ---

inline constexpr std::uint64_t kRingUs = kStrikeLateUs + 500'000;  // a ring keeps this long (past kStrikeLateUs
                                                                    // by the copy's slack and a display delay)

// Places over the last second, oldest first: the victim's own Link (each
// frame) and its copy of each player (each sample it received).
class PlaceRing {
public:
    void Push(std::uint64_t t_us, const Vec3& at) {
        if (!places_.empty() && t_us < places_.back().t_us) places_.clear();  // a clock step: start again
        places_.push_back({t_us, at});
        while (!places_.empty() && t_us - places_.front().t_us > kRingUs) places_.pop_front();
    }
    void Clear() { places_.clear(); }
    // The place nearest `t_us`, within `slack_us`; nothing when the ring has
    // none that near.
    std::optional<Vec3> At(std::uint64_t t_us, std::uint64_t slack_us) const {
        std::optional<Vec3> best;
        std::uint64_t best_gap = 0;
        for (const auto& p : places_) {
            const std::uint64_t gap = p.t_us > t_us ? p.t_us - t_us : t_us - p.t_us;
            if (gap <= slack_us && (!best || gap < best_gap)) {
                best = p.at;
                best_gap = gap;
            }
        }
        return best;
    }
    bool Empty() const { return places_.empty(); }
    // The point of the ring's path nearest `point`, among its places from `from_us` on and the straight
    // lines between two neighbours that are joined: no more than kJoinUs apart in time AND no farther apart
    // than kJoinMps covers in that time plus kJoinSlackM (a gap is not a path, and a warp is not one either,
    // however close its two samples are in time: at a sample each 33-50 ms the time alone would join a warp
    // of any length, and every point of that line would pass as the attacker's place). Nothing when
    // the ring has no place from then on. The attacker's place is checked with it: the strike's `from` is
    // where the attacker stood when it HIT, which is later than `seen_us` by the copy's display delay and one
    // trip, so a running attacker is not where it was at `seen_us` (at 7 m/s and 200 ms: 1.4 m).
    std::optional<Vec3> NearestSince(std::uint64_t from_us, const Vec3& point) const {
        std::optional<Vec3> best;
        float best_d2 = 0.0f;
        const auto take = [&](const Vec3& c) {
            const float dx = c[0] - point[0], dy = c[1] - point[1], dz = c[2] - point[2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (!best || d2 < best_d2) {
                best = c;
                best_d2 = d2;
            }
        };
        for (std::size_t i = 0; i < places_.size(); ++i) {
            const Place& p = places_[i];
            if (p.t_us < from_us) continue;
            take(p.at);
            if (i + 1 >= places_.size() || places_[i + 1].t_us - p.t_us > kJoinUs) continue;
            const Vec3& q = places_[i + 1].at;
            const float ex = q[0] - p.at[0], ey = q[1] - p.at[1], ez = q[2] - p.at[2];
            const float len2 = ex * ex + ey * ey + ez * ez;
            if (!(len2 > 1e-8f)) continue;
            const float far = kJoinMps * static_cast<float>(places_[i + 1].t_us - p.t_us) * 1e-6f + kJoinSlackM;
            if (!(len2 <= far * far)) continue;  // a warp: two places, no path between them
            const float u = std::clamp(
                ((point[0] - p.at[0]) * ex + (point[1] - p.at[1]) * ey + (point[2] - p.at[2]) * ez) / len2, 0.0f,
                1.0f);
            take(Vec3{p.at[0] + u * ex, p.at[1] + u * ey, p.at[2] + u * ez});
        }
        return best;
    }
    static constexpr std::uint64_t kJoinUs = 250'000;
    // The fastest move followed as a path. A bound we chose, not a value read from the game (Link's top speed
    // on foot, on a horse or falling is UNKNOWN here): a faster honest move is only checked at its samples, so
    // the cost of a bound too low is a refused strike (`out of reach`), never a hit from a place nobody was.
    static constexpr float kJoinMps = 30.0f;
    static constexpr float kJoinSlackM = 0.5f;  // the jitter of two samples (kJitterM)

private:
    struct Place {
        std::uint64_t t_us;
        Vec3 at;
    };
    std::deque<Place> places_;
};

// --- Replays (5.6): a strike's seq must be newer than the last taken ---

class SeqGate {
public:
    // True when `seq` is newer than the last one seen from `attacker`; then it
    // is the last one. A repeated or older seq is false (dropped, no result).
    bool Take(std::uint8_t attacker, std::uint32_t seq) {
        auto it = last_.find(attacker);
        if (it != last_.end() && seq <= it->second) return false;
        last_[attacker] = seq;
        return true;
    }
    // The attacker left (PLAYER_LEFT) or joined again (PLAYER_JOINED): its
    // game counts from 1 again (review LOW note 1).
    void Forget(std::uint8_t attacker) { last_.erase(attacker); }
    void Reset() { last_.clear(); }

private:
    std::map<std::uint8_t, std::uint32_t> last_;
};

// --- The victim's checks (5.6) ---

inline constexpr std::uint64_t kOwnRingSlackUs = 50'000;  // our own ring has a place each frame
inline constexpr std::uint64_t kCopyRingSlackUs = 100'000;
inline constexpr float kJitterM = 0.5f;      // sample interpolation and jitter
inline constexpr float kBodyLevelM = 1.0f;   // the body, level (today's numbers)
inline constexpr float kSwordReachFloorM = CoopPvp::kSwordReachM;  // a weapon without a Range: 1.3 m
inline constexpr float kShotReachM = 1.5f;
inline constexpr float kBlastReachM = 3.0f;  // today's bomb reach

// The victim's view of every other player's made objects (shots and blasts), from the spawn sync's own
// messages (OBJECT_SPAWN, OBJECT_SAMPLE, OBJECT_REMOVE of a made object; docs/objects.md), so a shot or blast
// strike is checked against the object it names (5.6): it must be the attacker's, our game must have had it, and
// the hit place must be on or near its path. The path is its places in order (the spawn place, each sample, the
// remove's end place) joined by straight lines, plus the last place carried on along its velocity for the time
// since that sample came, at most kStrikeLateUs: an arrow's next sample, or its remove, may come after the strike
// (they are sent by the spawn sync a walk or two after the hit), and an arrow flies 3 m or more between two
// samples. Times are the victim's own steady clock at receipt. Objects are kept kKeepUs after their last news.
class MadePaths {
public:
    static constexpr std::uint64_t kKeepUs = kStrikeLateUs + 1'000'000;
    static constexpr std::size_t kObjects = 64;  // the oldest are dropped past this (16 players, 4 shots each)
    static constexpr std::size_t kPlaces = 64;   // per object: a 2 s flight at 30 samples a second

    // `cause`: the made object's item (CoopProjectiles::CauseOf of its actor), for KeyOfStrike; 0 not known.
    void Spawn(const proto::ObjectId& id, const Vec3& at, std::uint64_t now_us, std::uint8_t cause = 0) {
        if (Place(id, at, std::nullopt, now_us) && cause != 0) {
            for (auto& o : objects_) {
                if (o.id == id) o.cause = cause;
            }
        }
    }
    // The cause its OBJECT_SPAWN named, while it is kept; nothing when not known.
    std::optional<std::uint8_t> Cause(const proto::ObjectId& id, std::uint8_t maker, std::uint64_t now_us) const {
        if (maker == 0 || id.maker != maker) return std::nullopt;
        for (const auto& o : objects_) {
            if (o.id == id && o.cause != 0 && now_us >= o.last_us && now_us - o.last_us <= kKeepUs) return o.cause;
        }
        return std::nullopt;
    }
    // design-sync-smoothness-0152 P2: `sent_us` is the sample's own stamp (server time; 0: none). OBJECT_SAMPLE comes
    // order-free: one older than the newest taken for the object came late and is not its newest place.
    void Sample(const proto::ObjectId& id, const std::optional<Vec3>& at, const std::optional<Vec3>& velocity,
                std::uint64_t now_us, std::uint64_t sent_us = 0) {
        if (!at) return;
        const auto it = std::find_if(objects_.begin(), objects_.end(), [&](const Object& o) { return o.id == id; });
        if (it != objects_.end() && proto::late_stamp(sent_us, it->sent_us)) return;
        if (Place(id, *at, velocity, now_us) && sent_us != 0) {
            const auto placed = std::find_if(objects_.begin(), objects_.end(), [&](const Object& o) { return o.id == id; });
            if (placed != objects_.end()) placed->sent_us = sent_us;
        }
    }
    void Remove(const proto::ObjectId& id, const Vec3& at, std::uint64_t now_us) {
        if (Place(id, at, std::nullopt, now_us)) {
            for (auto& o : objects_) {
                if (o.id == id) o.gone = true;
            }
        }
    }
    void Clear() { objects_.clear(); }
    // Player `maker` left or joined: its objects go.
    void Forget(std::uint8_t maker) {
        std::erase_if(objects_, [maker](const Object& o) { return o.id.maker == maker; });
    }
    std::size_t Size() const { return objects_.size(); }

    // The distance from `hit` to the path of `id`, or nothing when we do not have it as a made object of `maker`
    // (another player's, never seen here, or kept past kKeepUs).
    std::optional<float> Gap(const proto::ObjectId& id, std::uint8_t maker, const Vec3& hit,
                             std::uint64_t now_us) const {
        if (id.kind != proto::ObjectKind::made || maker == 0 || id.maker != maker) return std::nullopt;
        for (const auto& o : objects_) {
            if (o.id != id || o.places.empty() || now_us < o.last_us || now_us - o.last_us > kKeepUs) continue;
            float best = Distance3(o.places.front(), hit);
            for (std::size_t i = 0; i + 1 < o.places.size(); ++i) {
                best = std::min(best, Segment(o.places[i], o.places[i + 1], hit));
            }
            if (!o.gone && o.velocity) {
                const float s = static_cast<float>(std::min(now_us - o.last_us, kStrikeLateUs)) * 1e-6f;
                const Vec3& p = o.places.back();
                const Vec3& v = *o.velocity;
                best = std::min(best, Segment(p, Vec3{p[0] + v[0] * s, p[1] + v[1] * s, p[2] + v[2] * s}, hit));
            }
            return best;
        }
        return std::nullopt;
    }

private:
    struct Object {
        proto::ObjectId id;
        std::vector<Vec3> places;
        std::optional<Vec3> velocity;
        std::uint64_t last_us = 0;
        bool gone = false;
        std::uint8_t cause = 0;
        std::uint64_t sent_us = 0;  // design-sync-smoothness-0152 P2: the newest sample's stamp taken (Sample)
    };
    static float Distance3(const Vec3& a, const Vec3& b) {
        const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }
    static float Segment(const Vec3& a, const Vec3& b, const Vec3& p) {
        const float ex = b[0] - a[0], ey = b[1] - a[1], ez = b[2] - a[2];
        const float len2 = ex * ex + ey * ey + ez * ez;
        if (!(len2 > 1e-8f)) return Distance3(a, p);
        const float u =
            std::clamp(((p[0] - a[0]) * ex + (p[1] - a[1]) * ey + (p[2] - a[2]) * ez) / len2, 0.0f, 1.0f);
        return Distance3(Vec3{a[0] + u * ex, a[1] + u * ey, a[2] + u * ez}, p);
    }
    static bool FiniteV(const Vec3& v) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }
    // False when the place is not taken (not a made object, not finite).
    bool Place(const proto::ObjectId& id, const Vec3& at, const std::optional<Vec3>& velocity, std::uint64_t now_us) {
        if (id.kind != proto::ObjectKind::made || id.maker == 0 || !FiniteV(at)) return false;
        std::erase_if(objects_, [&](const Object& o) { return now_us < o.last_us || now_us - o.last_us > kKeepUs; });
        auto it = std::find_if(objects_.begin(), objects_.end(), [&](const Object& o) { return o.id == id; });
        if (it == objects_.end()) {
            if (objects_.size() >= kObjects) objects_.erase(objects_.begin());
            objects_.push_back(Object{id, {}, std::nullopt, now_us, false, 0, 0});
            it = std::prev(objects_.end());
        }
        if (it->gone) return true;  // its end is its last place
        if (it->places.size() >= kPlaces) it->places.erase(it->places.begin());
        it->places.push_back(at);
        if (velocity && FiniteV(*velocity)) it->velocity = velocity;
        it->last_us = now_us;
        return true;
    }
    std::vector<Object> objects_;
};

// Din's Fire (a cast, source other): which players cast one, from their LINK_EFFECT "DinFire" start and end
// (row 343, CoopSpawn::CastFieldKey; the cast's dome is an actor of its own, not a made object). A strike from a
// cast counts only while that player's cast is live here or ended no longer than kAfterUs ago (its end can come
// before the strike: the dome goes as it hits). Times: the victim's steady clock at receipt.
class CastWatch {
public:
    static constexpr std::uint64_t kAfterUs = kStrikeLateUs;

    void See(std::uint8_t player, bool end, std::uint64_t now_us) {
        if (player == 0 || player > proto::kMaxPlayers) return;
        auto& c = casts_[player];
        if (end) {
            if (c.live) c.ended_us = now_us == 0 ? 1 : now_us;
            c.live = false;
        } else {
            c.live = true;
            c.ended_us = 0;
        }
    }
    bool Casting(std::uint8_t player, std::uint64_t now_us) const {
        if (player == 0 || player > proto::kMaxPlayers) return false;
        const auto& c = casts_[player];
        return c.live || (c.ended_us != 0 && now_us >= c.ended_us && now_us - c.ended_us <= kAfterUs);
    }
    void Forget(std::uint8_t player) {
        if (player != 0 && player <= proto::kMaxPlayers) casts_[player] = {};
    }
    void Clear() { casts_ = {}; }

private:
    struct Cast {
        bool live = false;
        std::uint64_t ended_us = 0;
    };
    std::array<Cast, proto::kMaxPlayers + 1> casts_{};
};

// What the victim's game knows for one strike.
struct StrikeView {
    CoopPvp::Local local;                 // our game this frame
    CoopPvp::Hitter attacker;             // the attacker as presence knows it
    bool downed = false;                  // our Link is downed or dead (coop_dbno)
    const PlaceRing* own = nullptr;       // our Link's places
    const PlaceRing* attacker_ring = nullptr;  // our copy of the attacker's places
    // The weapon's reach from the game's data (WeaponParam.Range of the
    // weapon PLAYER_EQUIP says the attacker holds); nothing: it has none.
    std::optional<float> weapon_range;
    // A shot or blast: how far the hit place is from the path our game has for the strike's object
    // (MadePaths::Gap); nothing when our game does not have that object as the attacker's.
    std::optional<float> object_gap;
    // Din's Fire (source other): the attacker cast one that is live here or ended no longer than
    // CastWatch::kAfterUs ago (CastWatch::Casting).
    bool attacker_cast = false;
    // The server time at which we saw the attacker FALL (FallWatch::Since: its status went from here to dead);
    // 0: it did not fall, or since when is not known.
    std::uint64_t attacker_fell_us = 0;
};

// Both hit at once (5.6): two players swing in the same moment and one of the two strikes downs its victim. The
// downed game's own strike was swung before it fell and is on its way; it counts (a trade, as two of the game's
// enemies trade), also when the news of the fall (channel 0) overtakes the strike (channel 2, sent again after a
// lost packet). So an attacker that FELL no longer than this ago is not kept off for it. Only a fall has the
// grace: a pause, a load, a cutscene or a menu keeps a strike off at once, as before.
inline constexpr std::uint64_t kTradeGraceUs = 200'000;
// A fall no sooner than this after the last one is a new fall. A status flapping dead / not dead faster does not
// open the grace again and again: it stays measured from the first fall.
inline constexpr std::uint64_t kFallAgainUs = 1'000'000;

// Since when one player is fallen, from its status as we see it each frame. A fall is the status going from
// "here" (no away bit) to dead: a player that was already away (in a menu, paused, loading, in a cutscene) and
// then says dead swung nothing just before, so that is no fall with a grace.
class FallWatch {
public:
    void See(std::uint8_t status, std::uint64_t now_us) {
        const bool dead = (status & proto::status::dead) != 0;
        if (dead && !dead_ && !was_away_ &&
            (fell_us_ == 0 || now_us < fell_us_ || now_us - fell_us_ > kFallAgainUs)) {
            fell_us_ = now_us == 0 ? 1 : now_us;
            graced_ = true;
        } else if (dead && !dead_) {
            graced_ = false;  // dead again too soon, or from away: no grace for this one
        }
        dead_ = dead;
        was_away_ = CoopPvp::Guarded(status);
    }
    // The time of the fall while the player is dead and that fall has the grace, else 0.
    std::uint64_t Since() const { return dead_ && graced_ ? fell_us_ : 0; }

private:
    std::uint64_t fell_us_ = 0;
    bool dead_ = false;
    bool was_away_ = false;
    bool graced_ = false;
};

inline bool AttackerAway(const StrikeView& v, std::uint64_t now_us) {
    if (!CoopPvp::Guarded(v.attacker.status)) return false;
    // Away. Without the dead bit it is no fall: kept off at once. With it: the fall's grace.
    if ((v.attacker.status & proto::status::dead) == 0) return true;
    return !(v.attacker_fell_us != 0 && now_us >= v.attacker_fell_us &&
             now_us - v.attacker_fell_us <= kTradeGraceUs);
}

// The attacker's ring takes only samples of the scene it is the ring of (5.6, "rings are one scene's"). A sample
// carries no scene of its own; presence keeps the sequence of the sample that last set the player's scene. When
// we see the scene change we keep that sequence, and a sample before it (the old scene's samples that came in
// the same tick, still in presence's queue) is not taken. `from_seq` nothing: no scene seen yet, every sample.
// Sequences wrap (as presence's sequence_after).
inline bool SampleOfScene(std::uint32_t sequence, const std::optional<std::uint32_t>& from_seq) {
    return !from_seq || static_cast<std::int32_t>(sequence - *from_seq) >= 0;
}

inline float Distance(const Vec3& a, const Vec3& b) {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

inline bool Finite(const Vec3& v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

// The hit's place on the body standing at `feet` (y up), with the jitter.
inline bool OnBody(const Vec3& hit, const Vec3& feet) {
    const float dx = hit[0] - feet[0], dz = hit[2] - feet[2];
    const float dy = hit[1] - feet[1];
    return std::sqrt(dx * dx + dz * dz) <= kBodyLevelM + kJitterM && dy >= CoopPvp::kBodyLowM - kJitterM &&
           dy <= CoopPvp::kBodyHighM + kJitterM;
}

// The sword's or body's reach: the weapon's Range, never less than 1.3 m,
// plus the jitter.
inline float SwordReach(std::optional<float> weapon_range) {
    const float range = weapon_range && std::isfinite(*weapon_range) ? *weapon_range : 0.0f;
    return std::max(range, kSwordReachFloorM) + kJitterM;
}

// A sword strike's reach on the victim's game: its weapon's Range (weapon_range); any other source has no Range.
// (design-form-attack A3m: the formed attacker's kind reach is gone with the form strike: a form sends none.)
inline float StrikeReach(const StrikeView& v, proto::PvpSource source) {
    if (source != proto::PvpSource::sword) return SwordReach(std::nullopt);
    return SwordReach(v.weapon_range);
}

// The kept-off cases of today's PvP (coop_pvp.cpp Victim::Hit) plus a
// downed or dead Link, one up again under CoopPvp::kUpGraceUs (local.rising),
// and a copy of the attacker we do not know.
inline bool KeptOff(const StrikeView& v, std::uint64_t now_us) {
    const auto& l = v.local;
    const auto& a = v.attacker;
    return v.downed || l.rising || !l.life || *l.life <= 0 || l.event || CoopPvp::Guarded(l.status) || !l.scene ||
           !a.known || AttackerAway(v, now_us) || !a.scene || !coop::protocol::same_place(*a.scene, *l.scene);
}

// Row 388 (OWNER, rc4: "some hits still do not register"; rule: NO invincibility frames in PvP, every hit that lands
// on the ATTACKER's screen damages the other player, attacker-authoritative). A strike is the attacker's game's own
// hit on its copy of us, so it is kept off only where our game cannot take any hit at all: our Link downed or dead
// (no life), an event our Link is in, paused / in a menu / loading (Guarded), no scene read, or an attacker not in
// the room. No mercy, no get-up grace, no rewind (reach, late) and no check of the attacker's own state: in the
// owner's rc4 game (offline/owner-rc4, game-out-A) those refused 27 of 61 strikes P2's screen showed landing (15 the
// 800 ms mercy, 4 out of reach, 8 while dead: only those 8 stay refused).
inline bool VictimOut(const StrikeView& v) {
    const auto& l = v.local;
    return v.downed || l.rising || !l.life || *l.life <= 0 || l.event || CoopPvp::Guarded(l.status) || !l.scene ||
           !v.attacker.known;
}
inline std::optional<proto::PvpOutcome> TrustedRefusal(const proto::PvpStrike& s, const StrikeView& v) {
    if (VictimOut(v)) return proto::PvpOutcome::kept_off;
    if (!Finite(s.at) || !Finite(s.from)) return proto::PvpOutcome::out_of_reach;  // a broken message, no hit
    return std::nullopt;
}

// The rewind checks of 5.6 (gap 9): what a victim-authoritative rule would refuse. Since row 388 path B no longer
// refuses on it (TrustedRefusal decides); the glue logs it next to a taken strike, to see lag in owner logs.
// Nothing when the strike passes; else the outcome it would have answered with.
inline std::optional<proto::PvpOutcome> Refusal(const proto::PvpStrike& s, const StrikeView& v,
                                                std::uint64_t now_us) {
    if (KeptOff(v, now_us) || v.own == nullptr || v.attacker_ring == nullptr) return proto::PvpOutcome::kept_off;
    // Never wrapped: a seen_us after now is as late as one too old.
    if (s.seen_us > now_us || now_us - s.seen_us > kStrikeLateUs) return proto::PvpOutcome::late;
    if (!Finite(s.at) || !Finite(s.from)) return proto::PvpOutcome::out_of_reach;
    // Where we were when the attacker saw us.
    const auto we = v.own->At(s.seen_us, kOwnRingSlackUs);
    if (!we || !OnBody(s.at, *we)) return proto::PvpOutcome::out_of_reach;
    // Where we saw the attacker between then and now: the strike's `from` is its place when it hit, later than
    // `seen_us` by its display delay of us and a trip (a running or jumping attacker moved meanwhile). `they` is
    // the point of our own samples' path nearest to what it says; it must be within the jitter of it.
    const auto they = v.attacker_ring->NearestSince(
        s.seen_us > kCopyRingSlackUs ? s.seen_us - kCopyRingSlackUs : 0, s.from);
    if (!they || Distance(s.from, *they) > kJitterM) return proto::PvpOutcome::out_of_reach;
    switch (s.source) {
        case proto::PvpSource::shot:
        case proto::PvpSource::blast: {
            // The attacker's own object (MadePaths::Gap: made by it, had here), its path within the reach.
            if (!v.object_gap) return proto::PvpOutcome::out_of_reach;
            const float reach = s.source == proto::PvpSource::shot ? kShotReachM : kBlastReachM;
            if (!(*v.object_gap <= reach)) return proto::PvpOutcome::out_of_reach;
            break;
        }
        case proto::PvpSource::other:
            // Din's Fire: the attacker cast one (CastWatch). Its dome's size is not read from the game, so no
            // reach is guessed: the hit place on our body and the attacker's place above are the checks.
            // Without a cast: the body's own reach, as a sword without a Range (older games never send `other`).
            if (v.attacker_cast) break;
            [[fallthrough]];
        case proto::PvpSource::sword:
        default:
            if (Distance(*they, s.at) > StrikeReach(v, s.source)) {
                return proto::PvpOutcome::out_of_reach;
            }
            break;
    }
    return std::nullopt;
}

// --- Path B only: the amount from the victim's own tables (5.4) ---

// pvp-knockdown: a strike's kind also carries the hit record's STRENGTH word (CoopHitReplay::kRecStrength, the
// record's +0x2d0: the attack's DamageIntensity and KnockbackIntensity as the attacker's game filled them) in its last
// word, so the victim's replay knocks down for a finisher or a spin as the game does. No new field: PVP_STRIKE and
// PVP_RESULT stay as they are on the wire (server untouched), and a kind from an older game has 0 there (the
// template's plain slash, as before). The game's own word at that place (+0x278) was 0 in every record seen (91 of 91
// in offline/owner-rc0130-f2ec-snap-0410, sword, spin and seed; kHitTemplate's too) and is written as 0.
inline constexpr std::size_t kKindStrength = proto::kPvpKindWords - 1;
// The kind a strike carries for a hit record's kind words and its strength word.
inline proto::PvpKind StrikeKind(proto::PvpKind record_kind, std::uint32_t record_strength) {
    record_kind[kKindStrength] = record_strength;
    return record_kind;
}
// A received kind's two parts: the words that go into the game's record, and the strength word (0: none).
inline proto::PvpKind RecordKind(proto::PvpKind kind) {
    kind[kKindStrength] = 0;
    return kind;
}
inline std::uint32_t KindStrength(const proto::PvpKind& kind) { return kind[kKindStrength]; }

// The kind's key: its first two words (the attack kind, as the record's
// header carries it: CoopHitReplay::kRecKind).
inline std::uint64_t KindKey(const proto::PvpKind& kind) {
    return (static_cast<std::uint64_t>(kind[0]) << 32) | kind[1];
}

// The victim's own copy of the game's tables, read from its romfs.
// build-pvp-guard-reaction-p3: a Life's guard-type words (offsets beside the Life step's, CopyLifeStep's kCopyLifeHurt)
// and the two values Tables::GuardWords names (the game's guard-type enum, notes below at OurGuardWord).
inline constexpr std::uint64_t kLifeDefenderGuardType = 0xf4;  // Life+0xf4 (u32), read at main+0x49f950
inline constexpr std::uint64_t kLifeGuardWordFlags = 0xdf;     // Life+0xdf: bit 2 = the defender word is set
inline constexpr std::uint8_t kDefenderWordBit = 1u << 2;
inline constexpr std::uint32_t kGuardTypeNotSet = 9;
inline constexpr std::uint32_t kGuardSuccess = 3;
inline constexpr std::uint32_t kGuardSuccessRepelAttacker = 4;

struct Tables {
    // WeaponParam BaseAttack by the weapon's id as PLAYER_EQUIP names it.
    std::map<std::uint32_t, std::int32_t> base_attack;
    // GameBalance/AttackParam/Player(_Child): DamageMultiplier by kind key.
    std::map<std::uint64_t, float> multiplier;
    // Link's DamageRates for the kind's damage type (DamageParameters/Player:
    // every one 1.0).
    float damage_rate = 1.0f;
    // Life units per point of attack (the game's own; U7 reads it).
    std::int32_t life_per_attack = 1;
    // build-pvp-shield-block-p2b: each shield's ShieldParam BadConditionAttackGuard, by ShieldId, as a mask of
    // BadCondition bits (bit set = the shield guards a strike that carries that condition). A shield not named here
    // guards every strike (today's rule).
    std::map<std::uint32_t, std::uint16_t> shield_guards;
    // build-pvp-guard-reaction-p3: the guard-type words we write (GuardWords below, cited in FirstTables).
    struct GuardWords {
        std::uint32_t defender = kGuardSuccess;  // our Link, the victim of a guarded strike
        std::uint32_t copy = kGuardSuccessRepelAttacker;  // a copy guarding toward us, for our Link's strike
    } guard_words;
};

// The amount our game counts for a strike's kind with the attacker's weapon,
// or nothing when the tables do not name the weapon or the kind (answered
// kept off). The attacker's own amount is never used.
inline std::optional<std::int32_t> PathBAmount(const Tables& t, std::uint32_t weapon,
                                               const proto::PvpKind& kind) {
    const auto w = t.base_attack.find(weapon);
    const auto k = t.multiplier.find(KindKey(kind));
    if (w == t.base_attack.end() || k == t.multiplier.end()) return std::nullopt;
    if (!std::isfinite(k->second) || !std::isfinite(t.damage_rate)) return std::nullopt;
    const double raw = static_cast<double>(w->second) * t.life_per_attack * k->second * t.damage_rate;
    const auto amount = static_cast<std::int32_t>(std::lround(std::clamp(raw, 0.0, double(proto::kMaxPvpLife))));
    return amount;
}

// Where a path B take came from (logged with each strike).
// `native`: no take at all; the strike settled a hit our own game already dealt (NativeLedger).
// `known`: a melee strike the game counted 0 for took the count the attacker's game last made for the same weapon
// and kind (KnownCounts); `weapon`: none was seen yet, it took the weapon's own BaseAttack (sweep-fix-b1).
// Kept after `native` so the older values keep their numbers.
enum class CountFrom : std::uint8_t { table, game, fallback, capped, native, known, weapon };

struct PathBCount {
    std::int32_t amount = 0;
    CountFrom from = CountFrom::game;
};

// sweep-fix-b1 (owner rc0130 game B, row B1: the same Kokiri Sword slash took 1 or 2 quarter hearts by turns).
// Root cause: on the attacker's game its copy of us is still in the game's own invincible frames after the last
// hit (the copy's Life keeps them: CopyLives holds only its death), so the game still makes a hit record of the
// same kind but with no attack in it (game-out-A U2 lines: word 2 0xffffffff, words 4-5 0, Life +0x228 0) and
// sends 0. Row 388 takes every landed swing on the victim (no invincible frames in PvP), so the 0 strike took the
// 242 table's sword amount (2) while the game's own count for that weapon and kind is 1.
// KnownCounts keeps, per attacker, the last count its game made (non-zero, under our ceiling) for each weapon and
// kind (KindKey: the record's attack kind words, the same in both records), and a 0 strike of that weapon and kind
// takes it: every slash takes the game's own amount, the spin and jump keep theirs, each sword its own.
class KnownCounts {
public:
    static constexpr std::size_t kPerPlayer = 32;  // weapons x kinds a player uses: a few; a bound, not a value
    void Note(std::uint8_t number, std::uint32_t weapon, const proto::PvpKind& kind, std::int32_t count) {
        if (number < 1 || number > proto::kMaxPlayers || count <= 0) return;
        auto& m = counts_[number];
        const Key k{weapon, KindKey(kind)};
        if (m.size() >= kPerPlayer && m.find(k) == m.end()) m.erase(m.begin());
        m[k] = count;
    }
    std::optional<std::int32_t> Count(std::uint8_t number, std::uint32_t weapon, const proto::PvpKind& kind) const {
        if (number < 1 || number > proto::kMaxPlayers) return std::nullopt;
        const auto& m = counts_[number];
        const auto it = m.find(Key{weapon, KindKey(kind)});
        if (it == m.end()) return std::nullopt;
        return it->second;
    }
    void Forget(std::uint8_t number) {
        if (number >= 1 && number <= proto::kMaxPlayers) counts_[number].clear();
    }
    void Reset() {
        for (auto& m : counts_) m.clear();
    }

private:
    using Key = std::pair<std::uint32_t, std::uint64_t>;
    std::array<std::map<Key, std::int32_t>, proto::kMaxPlayers + 1> counts_{};
};

// The life a plain hit of `weapon` takes, the game's own number: its WeaponParam BaseAttack (our tables) times the
// game's life units per attack point (every DamageMultiplier of a plain slash 1.0, DamageRate 1.0: the Kokiri
// Sword's 1 is the count the attacker's game made, game-out-A U2 '+0x228 1'). Nothing: the tables do not name it.
inline std::optional<std::int32_t> WeaponCount(const Tables& t, std::uint32_t weapon) {
    const auto w = t.base_attack.find(weapon);
    if (w == t.base_attack.end() || w->second <= 0) return std::nullopt;
    return std::clamp<std::int32_t>(w->second * t.life_per_attack, 0, proto::kMaxPvpLife);
}

// The amount a strike takes (row 309, pvp-finish-309): our own tables' count where they name the attacker's weapon
// and the kind (PathBAmount; the attacker's number is then only compared), else the count the attacker's GAME made
// with its own damage step on our copy there (Life +0x228: the copy carries Link's own LifeParam and
// DamageParameters, every DamageRate 1.0, so that number is what the game deals Link for that weapon and attack:
// a Strong spin or jump more than a slash, the Master Sword more than the Kokiri Sword, a nut's or the boomerang's
// stun 0). The probe that would key the tables by the game's kind words (U2/U7) is not run (B #176), so the
// game's own count is what path B uses until it is. A sword or body strike the game counted 0 for (the copy's
// Life counts nothing while it is in its invincible frames: U1, sweep-fix-b1) takes, never 0: the count the
// attacker's game last made for the same weapon and kind (`known`, KnownCounts), else the weapon's own BaseAttack
// count (WeaponCount: a plain slash), else (no weapon our tables name) today's sword amount (CoopPvp::AmountOf,
// the 242 path's). Before sweep-fix-b1 every such 0 took AmountOf (2), double the Kokiri Sword's 1.
// A shot or blast keeps its 0: a stun.
// The attacker's number is a modified game's to choose, so it is held under OUR ceiling (not a game value, an
// anti-cheat bound set wide so no honest hit reaches it): kCountPerAttack quarter hearts per point of the
// weapon's BaseAttack as our tables have it (Kokiri Sword 2 hearts, Biggoron's 8), kCountNoWeapon for a strike
// whose weapon our tables do not name (none equipped, the broken knife). Over it: the ceiling (CountFrom::capped).
inline constexpr std::int32_t kCountPerAttack = 8;
inline constexpr std::int32_t kCountNoWeapon = 8;
inline std::int32_t CountCeiling(const Tables& t, std::uint32_t weapon) {
    const auto w = t.base_attack.find(weapon);
    const std::int32_t c = w != t.base_attack.end() && w->second > 0 ? w->second * kCountPerAttack : kCountNoWeapon;
    return std::clamp<std::int32_t>(c, 0, proto::kMaxPvpLife);
}
// `known`: KnownCounts::Count for this attacker, weapon and kind (nothing: none seen).
inline PathBCount CountPathB(const Tables& t, std::uint32_t weapon, const proto::PvpStrike& s,
                             std::optional<std::int32_t> known = std::nullopt) {
    if (const auto own = PathBAmount(t, weapon, s.kind)) {
        return {*own, CountFrom::table};
    }
    const std::int32_t game = std::clamp<std::int32_t>(s.amount, 0, proto::kMaxPvpLife);
    const std::int32_t ceiling = CountCeiling(t, weapon);
    if (game == 0 && s.source == proto::PvpSource::sword) {
        if (known && *known > 0) return {std::min(*known, ceiling), CountFrom::known};
        if (const auto plain = WeaponCount(t, weapon); plain && *plain > 0) return {*plain, CountFrom::weapon};
        return {CoopPvp::AmountOf(proto::DamageCause::sword), CountFrom::fallback};
    }
    if (game > ceiling) {
        return {ceiling, CountFrom::capped};
    }
    return {game, CountFrom::game};
}

// Path B's invincible time: today's kMercyUs after a taken strike, until U7
// shows the life replay sets the game's own (5.5).
class Mercy {
public:
    // (InSharedMercy: a time ahead of now is an ended session's, whose clock was higher. It refuses nothing.)
    bool Refuses(std::uint64_t now_us) const { return last_ && CoopPvp::InSharedMercy(*last_, now_us); }
    void Taken(std::uint64_t now_us) { last_ = now_us; }
    // The other path (today's PVP_HIT) hurt us at `at_us` (CoopPvp::LastHurt, the same server clock): its mercy
    // holds here too (row 309); an older time changes nothing.
    void Since(std::uint64_t at_us) {
        if (at_us != 0 && (!last_ || at_us > *last_)) last_ = at_us;
    }
    void Reset() { last_.reset(); }

private:
    std::optional<std::uint64_t> last_;
};

// --- Native hits on the victim (gap 4, reports/pvp-native-hit.md "Design") ---
//
// In the victim's game, the attacker's `_Pvp` copy swings the attacker's real sword actor. The game gives a sword
// its attack layer when it is put on its wielder (main+0x100a1e0 calls main+0x8d52f0(the sword's controller set, 0,
// layer); the layer from main+0x3e59e00 = {8, 8, 7, 9} by the wielder's affiliation): 7 (PlayerAttack) for a Player
// wielder, which never pairs with layer Player, so today a copy's sword never touches our Link. On layer 8
// (EnemyAttack) it touches our Link (PlayerReceipt holds bit 8) and nothing of the copies or enemies (EnemyReceipt,
// row 383, does not): our own game hits our Link the moment our screen shows the blade there, with the game's own
// guard check, knockback, invincible time and enemy-hit effect. These are the rules for it; coop_objects.cpp and
// the Life step (hookshot, patch 0007) run them.

inline constexpr std::uint32_t kLayerPlayerAttack = 7;  // PhiveConfig LayerSensorCollection[7]: a Player's weapon
inline constexpr std::uint32_t kLayerEnemyAttack = 8;   // [8]: pairs with layer Player (our Link)
inline constexpr std::uint64_t kSetLayer = 0x8d52f0;    // main+: (controller set, 0, layer); same layer: nothing
inline constexpr std::uint64_t kPartsControllerSet = 0x3b8;  // actor parts (actor+0x270) -> the controller set
inline constexpr std::uint32_t kBladeSlot = 0;          // EquipmentUser slot 0: the sword (hammer, stick)
inline constexpr std::uint64_t kBladeAgainMs = 250;     // a sword's layer asked again this often (the equip sets 7)
inline constexpr std::uint64_t kCreditUs = 2'000'000;   // a native hit waits this long for its strike
inline constexpr std::uint64_t kNetPaidUs = 1'000'000;  // after a strike path B took: that player's sword refused
inline constexpr float kNativeFromM = 1.0f;             // a hit's attacker place this near a copy's body is its
inline constexpr std::size_t kCreditsPerPlayer = 16;
// The game puts a new layer on a sensor at its next physics step after main+0x8d52f0 returned (main+0x8d53c0 only
// marks it pending, flag 0x1000): two frames at 30 fps cover it.
inline constexpr std::uint64_t kLayerLandMs = 67;

// When player n's copy's sword may hit our Link in our game.
struct GateInput {
    bool pvp_on = false;    // the session's PvP
    bool wanted = false;    // n's copy is the _Pvp actor (both native, pvp pack, n up)
    bool kept_off = false;  // KeptOff as for a strike of n: our Link downed or dead, event, menu, load, scene, n away
    bool mercy = false;     // our one invincible time for every path (Mercy::Refuses)
    bool paid = false;      // n's net-paid second (NativeLedger::PaidNow)
};
inline bool GateOpen(const GateInput& in) {
    return in.pvp_on && in.wanted && !in.kept_off && !in.mercy && !in.paid;
}
// The layer player n's copy's sword gets: the enemy's while the gate is open, else what the game gives a Player.
inline std::uint32_t BladeLayer(bool open) { return open ? kLayerEnemyAttack : kLayerPlayerAttack; }

// One `_Pvp` body of another player in our game, as the calc thread read it (its actor, the actor in its slot 0,
// its place). A player has up to two (the shown one and the parked twin or donor).
struct NativeBody {
    std::uint8_t number = 0;
    std::uint64_t actor = 0;
    std::uint64_t sword = 0;
    Vec3 at{};
};

// Whose a new hit on our Link is: `exact` when the hit's attacker (CoopHitReplay::ResolveAttacker of the record's
// handle) is a body or its sword; else the nearest body within kNativeFromM of the record's attacker place.
struct NativeMatch {
    std::uint8_t number = 0;
    bool exact = false;
};
inline NativeMatch NativeHitFrom(const std::vector<NativeBody>& bodies, std::uint64_t attacker, const Vec3& from) {
    if (attacker != 0) {
        for (const NativeBody& b : bodies) {
            if (b.number != 0 && (attacker == b.actor || attacker == b.sword)) return {b.number, true};
        }
    }
    NativeMatch best;
    if (!Finite(from)) return best;
    float best_m = kNativeFromM;
    for (const NativeBody& b : bodies) {
        if (b.number == 0 || !Finite(b.at)) continue;
        const float m = Distance(from, b.at);
        if (m <= best_m) {
            best_m = m;
            best = {b.number, false};
        }
    }
    return best;
}

// What our Link's Life step does with a new hit (`sum` the frame's damage the game is about to take):
// - nobody's: untouched;
// - a copy's hit while its gate is open: taken as the game counted it, and noted as credit;
// - a copy's hit while its gate is closed but its sword can still be on the enemy layer (`hot_bits`, BladeGate::Hot:
//   the layer we last asked is 8, or our 7 has not landed yet): refused, sum 0 (the game still plays the reaction,
//   takes nothing). Matched by its sword or body (the actor the game takes from the record's attacker handle,
//   CoopHitReplay::ResolveAttacker; the raw +0x240 word is a handle, never the actor), or by place alone;
// - a place match of a player whose sword is surely on 7 (gate closed, nothing pending): an enemy's hit beside its
//   copy, untouched. An exact word match while closed is refused all the same.
// - fix-pvp-gate-closed-hits-0142: a hit that would be refused while that player has a path-B take still OWED
//   (`owed` > 0, OwedTakes: its strike came first, its replay not taken yet) and the game counted it (sum > 0)
//   CARRIES that take: the game's own hit deals the strike's amount with its own reaction, once. The caller takes the
//   owed take off (OwedTakes::Take) and withdraws the replay. A guarded touch (sum 0) is refused as before.
struct NativeStepCall {
    std::int32_t take = 0;
    bool credit = false;
    bool refused = false;
    bool carried = false;
};
inline NativeStepCall NativeStep(const NativeMatch& m, std::int32_t sum, std::uint32_t open_bits,
                                 std::uint32_t hot_bits, std::int32_t owed = 0) {
    // A negative sum is a heal or a raise (pvp-feel's one heal path, CoopActorEvents::HealInStep, writes it as life
    // after us): never a copy's touch, never ours to change.
    if (m.number == 0 || m.number > proto::kMaxPlayers || sum < 0) return {sum, false, false};
    const std::uint32_t bit = 1u << m.number;
    if ((open_bits & bit) != 0) return {sum, true, false};
    if (m.exact || (hot_bits & bit) != 0) {
        if (owed > 0 && sum > 0) return {owed, false, false, true};
        return {0, false, true};
    }
    return {sum, false, false};
}

// fix-pvp-gate-closed-hits-0142: per player, the sword take path B decided last (DecidePathB took it, the replay is
// queued) that the replay has not dealt yet. Our copy of that player shows its swing one trip + buffer late, so its
// sword usually reaches our Link after the strike closed its gate: that hit (NativeStep's refusal) carries the take
// instead of the game playing a reaction for nothing and the replay landing 0.4 s later. Owed until taken (a carry),
// cleared when the replay is taken or the life written, gone after kNetPaidUs (the paid window it lives in).
class OwedTakes {
public:
    struct Owed {
        std::int32_t amount = 0;
        std::uint32_t seq = 0;  // the strike's
        std::uint64_t at_us = 0;
    };
    void Owe(std::uint8_t number, std::int32_t amount, std::uint32_t seq, std::uint64_t now_us) {
        if (number < 1 || number > proto::kMaxPlayers) return;
        owed_[number] = amount > 0 ? Owed{amount, seq, now_us == 0 ? 1 : now_us} : Owed{};
    }
    // The take still owed for `number` now (not taken off), or nothing.
    std::optional<Owed> Peek(std::uint8_t number, std::uint64_t now_us) const {
        if (number < 1 || number > proto::kMaxPlayers) return std::nullopt;
        const Owed& o = owed_[number];
        if (o.amount <= 0 || now_us < o.at_us || now_us - o.at_us >= kNetPaidUs) return std::nullopt;
        return o;
    }
    // Takes it off: a second contact of the same swing finds nothing owed (refused as before).
    std::optional<Owed> Take(std::uint8_t number, std::uint64_t now_us) {
        const auto o = Peek(number, now_us);
        Clear(number);
        return o;
    }
    void Clear(std::uint8_t number) {
        if (number >= 1 && number <= proto::kMaxPlayers) owed_[number] = Owed{};
    }
    void Reset() { owed_.fill(Owed{}); }

private:
    std::array<Owed, proto::kMaxPlayers + 1> owed_{};
};

// The victim's ledger (present thread): native hits taken, waiting for the attacker's strike that settles each.
class NativeLedger {
public:
    struct Credit {
        std::int32_t amount = 0;
        std::uint64_t at_us = 0;
    };
    void Note(std::uint8_t number, std::int32_t amount, std::uint64_t at_us) {
        if (number < 1 || number > proto::kMaxPlayers) return;
        auto& q = credits_[number];
        if (q.size() >= kCreditsPerPlayer) q.pop_front();
        q.push_back({std::max(amount, 0), at_us});
    }
    // The oldest credit of `number` still waiting (taken off the ledger), or nothing.
    std::optional<Credit> Settle(std::uint8_t number, std::uint64_t now_us) {
        if (number < 1 || number > proto::kMaxPlayers) return std::nullopt;
        auto& q = credits_[number];
        while (!q.empty() && Old(q.front(), now_us)) q.pop_front();
        if (q.empty()) return std::nullopt;
        const Credit c = q.front();
        q.pop_front();
        return c;
    }
    // The credits no strike settled in kCreditUs (they stay taken: our screen showed the blade on our Link).
    std::vector<std::pair<std::uint8_t, Credit>> Expire(std::uint64_t now_us) {
        std::vector<std::pair<std::uint8_t, Credit>> gone;
        for (std::uint8_t n = 1; n <= proto::kMaxPlayers; ++n) {
            auto& q = credits_[n];
            while (!q.empty() && Old(q.front(), now_us)) {
                gone.emplace_back(n, q.front());
                q.pop_front();
            }
        }
        return gone;
    }
    // Path B took a strike of `number` (no credit): its sword is refused for kNetPaidUs.
    void Paid(std::uint8_t number, std::uint64_t now_us) {
        if (number >= 1 && number <= proto::kMaxPlayers) paid_us_[number] = now_us == 0 ? 1 : now_us;
    }
    bool PaidNow(std::uint8_t number, std::uint64_t now_us) const {
        if (number < 1 || number > proto::kMaxPlayers || paid_us_[number] == 0) return false;
        return now_us >= paid_us_[number] && now_us - paid_us_[number] < kNetPaidUs;
    }
    std::size_t Waiting(std::uint8_t number) const {
        return number >= 1 && number <= proto::kMaxPlayers ? credits_[number].size() : 0;
    }
    void Forget(std::uint8_t number) {
        if (number < 1 || number > proto::kMaxPlayers) return;
        credits_[number].clear();
        paid_us_[number] = 0;
    }
    void Reset() {
        for (auto& q : credits_) q.clear();
        paid_us_.fill(0);
    }

private:
    // Never wrapped: a credit from after now (a clock step back) is as old as one past its time.
    static bool Old(const Credit& c, std::uint64_t now_us) { return c.at_us > now_us || now_us - c.at_us > kCreditUs; }
    std::array<std::deque<Credit>, proto::kMaxPlayers + 1> credits_{};
    std::array<std::uint64_t, proto::kMaxPlayers + 1> paid_us_{};
};

// Which copy sword's layer to ask the game for next (calc thread, one call a frame): a sword whose wanted layer is
// not the one we last asked for (new, or its gate changed) first, else the one asked longest ago once kBladeAgainMs
// have gone (the game's own equip sets 7 again).
struct Blade {
    std::uint8_t number = 0;
    std::uint64_t sword = 0;  // the sword actor
    std::uint64_t set = 0;    // its controller set (parts + kPartsControllerSet)
    std::uint32_t layer = 0;  // wanted
};
class BladeGate {
public:
    std::optional<Blade> Next(const std::vector<Blade>& live, std::uint64_t now_ms) {
        for (auto it = asked_.begin(); it != asked_.end();) {
            const bool here = std::any_of(live.begin(), live.end(), [&](const Blade& b) {
                return b.sword == it->first.first && b.set == it->first.second;
            });
            it = here ? std::next(it) : asked_.erase(it);
        }
        const Blade* again = nullptr;
        std::uint64_t again_ms = 0;
        for (const Blade& b : live) {
            if (b.sword == 0 || b.set == 0) continue;
            const auto it = asked_.find({b.sword, b.set});
            if (it == asked_.end() || it->second.layer != b.layer) return b;
            const std::uint64_t at = it->second.at_ms;
            if ((now_ms < at || now_ms - at >= kBladeAgainMs) && (again == nullptr || at < again_ms)) {
                again = &b;
                again_ms = at;
            }
        }
        if (again != nullptr) return *again;
        return std::nullopt;
    }
    void Called(const Blade& b, std::uint64_t now_ms) {
        asked_[{b.sword, b.set}] = Asked{b.number, b.layer, now_ms};
    }
    // Bit n: one of player n's live swords may still be on the enemy layer: the layer we last asked for it is 8, or
    // our ask for 7 has not had kLayerLandMs to land. A sword never asked has the game's own 7.
    std::uint32_t Hot(const std::vector<Blade>& live, std::uint64_t now_ms) const {
        std::uint32_t hot = 0;
        for (const Blade& b : live) {
            const auto it = asked_.find({b.sword, b.set});
            if (b.number == 0 || b.number > proto::kMaxPlayers || it == asked_.end()) continue;
            const Asked& a = it->second;
            const bool landing = now_ms >= a.at_ms && now_ms - a.at_ms < kLayerLandMs;
            if (a.layer == kLayerEnemyAttack || landing) hot |= 1u << b.number;
        }
        return hot;
    }
    // The layer last asked for that sword, if any.
    std::optional<std::uint32_t> LastAsked(std::uint64_t sword, std::uint64_t set) const {
        const auto it = asked_.find({sword, set});
        if (it == asked_.end()) return std::nullopt;
        return it->second.layer;
    }
    void Reset() { asked_.clear(); }

private:
    struct Asked {
        std::uint8_t number = 0;
        std::uint32_t layer = 0;
        std::uint64_t at_ms = 0;
    };
    std::map<std::pair<std::uint64_t, std::uint64_t>, Asked> asked_;
};

// --- One strike, path B, start to end ---

struct PathBInput {
    std::uint32_t weapon = 0;     // the attacker's weapon id (PLAYER_EQUIP)
    bool guarding = false;        // our Link guards toward the attacker, the game's rule (Guarding)
    bool guard_fails = false;     // the shield fails for this kind (BadConditionAttackGuard) or GuardBreakPower
};

struct PathBDecision {
    proto::PvpResult result;      // to send (player field 0)
    std::int32_t take = 0;        // life to take off our Link through the hit replay
    // Replay the kind on our Link (knockback, hurt reaction). Also when guarded, with take 0 (gap 6 of
    // reports/pvp-study.md): the game's own hit meets our raised shield, so its guard push and clang play as
    // when an enemy's blade meets it; before, a guarded strike played nothing on the victim's screen.
    bool replay = false;
    CountFrom from = CountFrom::game;  // where `take` came from (CountPathB)
    bool stun = false;  // design-pvp-nut-stun: a nut's stun (take 0, no record replayed): CoopPvpStunGame holds our Link
};

// design-pvp-nut-stun: a strike that is a nut's stun once taken: a shot the attacker's game counted 0 for, with the nut
// flash's kind words (IsNutFlash: the thrower sends only those as a shot naming its nut), taking 0.
// What our game says of a stun now (the glue's read): `refused` = one runs or just ended (CoopPvpStunGame::Refuses,
// the stun mercy); `carried` = our Link is lifted by another player (CoopLiftPlayerGame::Carried, design fact 17: the
// carry holds him already, gate S1).
struct StunGate {
    bool refused = false;
    bool carried = false;
    // Phase 4: the strike object's DamageCause (MadePaths::Cause, from the thrower's OBJECT_SPAWN; 0 not known).
    std::uint8_t object_cause = 0;
};
// Phase 4: or a shot / 0 whose object is the thrower's hookshot tip (its kind words are in no log: the hook is known
// by its object, review-0140-f s3). A hook whose object the spawn sync never told us is a no-life hit (as before).
inline bool IsStunStrike(const proto::PvpStrike& s, std::int32_t take, std::uint8_t object_cause = 0) {
    if (s.source != proto::PvpSource::shot || take != 0 || s.amount != 0) return false;
    return IsNutFlashWords(s.kind[0], s.kind[1]) ||
           object_cause == static_cast<std::uint8_t>(proto::DamageCause::hookshot);
}
// Phase 4: a taken damaging strike that ALSO stuns (the boomerang, by its kind words): the victim starts the round
// after the hit (CoopPvpStunGame::Start, after_hit: the hit's own flinch passes first). Its damage is never touched:
// the stun mercy refuses only the round (review-0140-f s1); a carried Link is never stunned (gate S1).
inline bool StunAfterHit(const proto::PvpStrike& s, const PathBDecision& d, bool carried) {
    return !carried && !d.stun && d.result.outcome == proto::PvpOutcome::taken && d.take > 0 &&
           StunKindOf(s.kind[0], s.kind[1]) == StunKind::boomerang;
}

// Path B: the checks, the guard, the mercy, the amount. Nothing when the
// strike is dropped with no result (another victim, our own, a repeated seq,
// PvP off).
inline std::optional<PathBDecision> DecidePathB(const proto::PvpStrike& s, bool pvp_on, const StrikeView& v,
                                                const PathBInput& in, const Tables& t, SeqGate& seq,
                                                Mercy& mercy, std::uint64_t now_us, NativeLedger* ledger = nullptr,
                                                std::optional<std::int32_t> legacy_paid = std::nullopt,
                                                KnownCounts* known = nullptr, StunGate stun_gate = {}) {
    const std::uint8_t self = v.local.self;
    if (!pvp_on || self == 0 || s.victim != self || s.player_number == self || s.player_number < 1 ||
        s.player_number > proto::kMaxPlayers || !seq.Take(s.player_number, s.seq)) {
        return std::nullopt;
    }
    PathBDecision d;
    d.result.attacker = s.player_number;
    d.result.seq = s.seq;
    d.result.kind = s.kind;
    d.result.at = s.at;
    const std::int32_t life = std::clamp<std::int32_t>(v.local.life.value_or(0), 0, proto::kMaxPvpLife);
    d.result.life = life;
    // Gap 4: our own game already dealt this swing (the copy's sword on our Link). The strike only settles it: the
    // game's count is the answer, nothing is taken again and no rewind check applies (the hit happened here).
    // Only a sword strike: a credit is a sword's touch, never the same hit as a shot, a blast or magic (review-b213-1).
    const bool sword = s.source == proto::PvpSource::sword;
    const bool shielded = in.guarding && !in.guard_fails;
    if (ledger != nullptr && sword) {
        // Row 388: a credit our game counted 0 for is settled only by our raised shield (the game's guard). One the
        // game's own invincible frames refused (0, no guard) is no answer: the strike is judged as one without it.
        if (const auto credit = ledger->Settle(s.player_number, now_us); credit && (credit->amount > 0 || shielded)) {
            d.from = CountFrom::native;
            d.result.outcome = credit->amount > 0 ? proto::PvpOutcome::taken : proto::PvpOutcome::guarded;
            d.result.amount = std::clamp<std::int32_t>(credit->amount, 0, proto::kMaxPvpLife);
            return d;
        }
    }
    // Row 388: the same swing's old PVP_HIT (242) already took its life here (an attacker's first hit of a kind,
    // before we drop its 242): the strike settles it, never a second take.
    // `legacy_paid`: the life that 242 took (LegacyLedger::SettleTaken); nothing: none.
    if (legacy_paid) {
        d.from = CountFrom::native;
        d.result.outcome = proto::PvpOutcome::taken;
        d.result.amount = std::clamp<std::int32_t>(*legacy_paid, 0, proto::kMaxPvpLife);
        return d;
    }
    if (const auto no = TrustedRefusal(s, v)) {
        d.result.outcome = *no;
        return d;
    }
    if (shielded) {
        d.result.outcome = proto::PvpOutcome::guarded;
        d.replay = true;  // take 0: the game's guard push (gap 6); nothing taken
        return d;
    }
    // Row 388: no mercy refusal (no invincible frames in PvP). The mercy is still noted below: it only closes the
    // native gate (GateInput::mercy) so the copy's sword on our Link and this strike never take one swing twice.
    // sweep-fix-b1: a melee strike the game counted 0 for takes the count its game last made for this weapon and
    // kind; a counted one is remembered for the next.
    const PathBCount count =
        CountPathB(t, in.weapon, s,
                   known != nullptr && sword ? known->Count(s.player_number, in.weapon, s.kind) : std::nullopt);
    if (known != nullptr && sword && (count.from == CountFrom::game || count.from == CountFrom::capped)) {
        known->Note(s.player_number, in.weapon, s.kind, count.amount);
    }
    d.from = count.from;
    if (IsStunStrike(s, count.amount, stun_gate.object_cause)) {
        // design-pvp-nut-stun: no life, no replay of the nut's record (the Player ignores it, fact 10): the stun is
        // our Link's own Paralyze (PathBApply::stun). Carried by another player (gate S1): kept off, as a downed
        // Link. One runs or just ended (the stun mercy): answered invincible. Nothing happens either way.
        if (stun_gate.carried) {
            d.result.outcome = proto::PvpOutcome::kept_off;
            return d;
        }
        if (stun_gate.refused) {
            d.result.outcome = proto::PvpOutcome::invincible;
            return d;
        }
        d.stun = true;
        d.replay = true;
        d.take = 0;
        d.result.outcome = proto::PvpOutcome::taken;
        d.result.amount = 0;
        d.result.life = life;
        return d;
    }
    d.take = std::min(count.amount, life);
    d.replay = true;
    d.result.outcome = in.guarding ? proto::PvpOutcome::guard_broken : proto::PvpOutcome::taken;
    d.result.amount = d.take;
    d.result.life = life - d.take;
    mercy.Taken(now_us);
    if (ledger != nullptr && sword) ledger->Paid(s.player_number, now_us);  // a late native hit of this swing: refused
    return d;
}

// How the victim applies a path B decision. With our own enemy form on, our Link's sensors carry the no-hit bit
// (coop_form_anchor.h) and the form's life is the enemy's own (design-form-damage D1): the strike is the game's hit on
// the FORM's Life (CoopObjects::HurtOurForm, `FormTake` of it); Link's hearts are never touched by a strike on a form.
// The decision is made with the form's life as our life (StrikeLife), so `take` and the result's life are the form's.
// A guarded strike (take 0) applies nothing then.
enum class PathBApply : std::uint8_t {
    none,         // nothing to replay (a settled, refused or dropped strike)
    link_native,  // the game's own hit on our Link (HurtOurLinkNative), as before
    form_life,    // our form is on: HurtOurForm(FormTake(take)), never our Link
    stun,         // design-pvp-nut-stun: a nut's stun (CoopPvpStunGame::Start); with our form on too (phase 2)
};
inline PathBApply ApplyPathB(const PathBDecision& d, bool our_form_on) {
    if (!d.replay) return PathBApply::none;
    if (d.stun) return PathBApply::stun;
    if (our_form_on) return d.take > 0 ? PathBApply::form_life : PathBApply::none;
    return PathBApply::link_native;
}
// design-form-damage D1 step 2: the life a strike is judged against: the form's own while our form is on and its life
// is read, else our Link's.
inline std::optional<std::int32_t> StrikeLife(std::optional<std::int32_t> link_life, bool our_form_on,
                                              std::optional<std::int32_t> form_life) {
    return our_form_on && form_life ? form_life : link_life;
}
// The amount given to the form's Life: the strike's own, held to 0..the form's MaxLife (max 0: not known, 0 given).
inline std::int32_t FormTake(std::int32_t take, std::int32_t form_max) {
    return std::clamp<std::int32_t>(take, 0, std::max<std::int32_t>(form_max, 0));
}

// --- Glue part 2: the pieces the hook's glue runs each frame ---

// The weapon ids path B's tables use, from the weapon PLAYER_EQUIP names (the puppet's gear "weapon" slot, its
// actor name: "Weapon_Sword_Kokiri", "..._Alb", "..._Look", "..._Blade5" all one weapon). 0: not known.
enum WeaponId : std::uint32_t {
    kWeaponNone = 0,
    kWeaponKokiri = 1,
    kWeaponMaster = 2,
    kWeaponBiggoron = 3,
    kWeaponGiant = 4,
    kWeaponBroken = 5,  // the Broken Giant's Knife / Broken Biggoron: no BaseAttack read yet
    kWeaponHammer = 6,
    kWeaponStick = 7,
};

inline bool Has(std::string_view text, std::string_view word) { return text.find(word) != std::string_view::npos; }

inline std::uint32_t WeaponOf(std::string_view weapon) {
    if (weapon.substr(0, 7) != "Weapon_") return kWeaponNone;
    if (Has(weapon, "Broken")) return kWeaponBroken;  // before Biggoron and Giant: "BrokenBiggoron", "BrokenGiant"
    if (Has(weapon, "Kokiri")) return kWeaponKokiri;
    if (Has(weapon, "Master")) return kWeaponMaster;
    if (Has(weapon, "Biggoron")) return kWeaponBiggoron;
    if (Has(weapon, "Giant")) return kWeaponGiant;
    if (Has(weapon, "Hammer")) return kWeaponHammer;
    if (Has(weapon, "Stick")) return kWeaponStick;
    return kWeaponNone;
}

// Path B's first tables (5.4): the weapons' BaseAttack as docs 5.4 lists them from WeaponParam (Kokiri Sword 1,
// Master Sword 2, Biggoron / Giant's Knife 4, Megaton Hammer 3, Deku Stick 2). The kinds' multipliers are NOT
// filled: their keys (the record's kind words) are read by U2/U7; until then a strike takes the count the
// attacker's game made on our copy (CountPathB), and a multiplier row added later wins over it.
// --- build-pvp-shield-block-p2b: the shield fails where the game says (BadConditionAttackGuard) ---
// No guard break between players: the game's own rule (Life/DamageParameters/Player, both ages:
// ExternalDamageParameters.OnlyAffectedByGuardBreakStrong = true; no row of GameBalance/AttackParam/Player(_Child)
// carries GuardBreakStrong; design-native-puppets-next "Changes" 12-11). So nothing here breaks a raised guard by a
// weapon's power: a guard fails only where the shield's own table says it does not guard that strike's condition.

// The shield ids, from the shield PLAYER_EQUIP names (gear slot "shield": "Weapon_Shield_Deku", "..._Look1" one shield).
enum ShieldId : std::uint32_t {
    kShieldNone = 0,
    kShieldDeku = 1,
    kShieldHylian = 2,
    kShieldMirror = 3,
};

inline std::uint32_t ShieldOf(std::string_view shield) {
    if (shield.substr(0, 14) != "Weapon_Shield_") return kShieldNone;
    if (Has(shield, "Deku")) return kShieldDeku;
    if (Has(shield, "Mirror")) return kShieldMirror;
    // Weapon_Shield_DarkLinkShield's pack carries Weapon_Shield_Hylian's ShieldParam.
    if (Has(shield, "Hylian") || Has(shield, "DarkLinkShield")) return kShieldHylian;
    return kShieldNone;
}

// The game's bad-condition types, in the game's own order (main's enum name table at main+0x3ef74ef: Burning,
// Frozen, ElectricShock, SleepParalysis, Restraint, ScorchingEnv, DekuNut, Boomerang, Hookshot, Hammer). These are
// the keys of ShieldParam.BadConditionAttackGuard (registered at main+0xabb8dc, field +0x14e).
enum class BadCondition : std::uint8_t {
    burning = 0,
    frozen = 1,
    electric_shock = 2,
    sleep_paralysis = 3,
    restraint = 4,
    scorching_env = 5,
    deku_nut = 6,
    boomerang = 7,
    hookshot = 8,
    hammer = 9,
};
inline constexpr std::uint16_t ConditionBit(BadCondition c) { return static_cast<std::uint16_t>(1u << static_cast<unsigned>(c)); }

// The condition a strike carries, from the game's own AttackParam rows of the attack:
// - a fire arrow: NormalArrow AttackParams[1] DamageElements [Fire] -> Burning; an ice arrow: AttackParams[2]
//   DamageElements [Frozen] -> Frozen (the light arrow's [Light] is no bad condition);
// - Din's Fire (a cast, source other; its actor ExpandFireField, CoopSpawn::CastFieldKey): ExpandFireField
//   AttackParams[0] DamageElements [Fire], DamageType Fire -> Burning.
// Nothing: no condition or not known (a sword, the hammer, a bomb, a seed, an unknown object, a form): the guard
// holds as before. The lit Deku Stick's rows (Player(_Child) AttackParam 1335702026 / 1726199609, DamageElements
// [Fire]) are not told apart from an unlit stick's on the wire, so a stick strike holds too.
inline std::optional<BadCondition> StrikeCondition(proto::PvpSource source, std::optional<std::uint8_t> object_cause) {
    using C = proto::DamageCause;
    if (source == proto::PvpSource::other) return BadCondition::burning;  // Din's Fire: the only cast
    if (source != proto::PvpSource::shot || !object_cause) return std::nullopt;
    switch (static_cast<C>(*object_cause)) {
        case C::fire_arrow: return BadCondition::burning;
        case C::ice_arrow: return BadCondition::frozen;
        default: return std::nullopt;
    }
}

// The shield fails this strike (PathBInput::guard_fails): our shield is in the tables and its
// BadConditionAttackGuard does not guard the strike's condition. An unknown shield or condition: the guard holds.
inline bool GuardFails(const Tables& t, std::uint32_t shield, std::optional<BadCondition> condition) {
    if (!condition) return false;
    const auto it = t.shield_guards.find(shield);
    if (it == t.shield_guards.end()) return false;
    return (it->second & ConditionBit(*condition)) == 0;
}

inline Tables FirstTables() {
    Tables t;
    t.base_attack = {{kWeaponKokiri, 1}, {kWeaponMaster, 2}, {kWeaponBiggoron, 4},
                     {kWeaponGiant, 4},  {kWeaponHammer, 3}, {kWeaponStick, 2}};
    // ShieldParam BadConditionAttackGuard (Pack/Actor/Weapon_Shield_<name>.pack.zs,
    // Component/ShieldParam/Weapon_Shield_<name>.game__component__ShieldParam.bgyml): every shield guards
    // ElectricShock, DekuNut, Boomerang, Hookshot, Hammer and not SleepParalysis, Restraint, ScorchingEnv (none of
    // which a shield can meet: a grab, a sleep, the hot air); Hylian and Mirror guard Burning and Frozen, the Deku
    // Shield does not (its wood MaterialParam IsBurn = true).
    constexpr std::uint16_t every = ConditionBit(BadCondition::electric_shock) | ConditionBit(BadCondition::deku_nut) |
                                    ConditionBit(BadCondition::boomerang) | ConditionBit(BadCondition::hookshot) |
                                    ConditionBit(BadCondition::hammer);
    constexpr std::uint16_t metal = every | ConditionBit(BadCondition::burning) | ConditionBit(BadCondition::frozen);
    t.shield_guards = {{kShieldDeku, every}, {kShieldHylian, metal}, {kShieldMirror, metal}};
    // build-pvp-guard-reaction-p3 (design-native-puppets-next Changes 2026-12-14, the p3-q DECISION): each Life plays
    // its own GuardReactionTable row for the word (romfs System/CombinationDataTableData/
    // game__life__GuardReactionTable_Default: GuardSuccess {Def InterruptGuard, Att None}, GuardSuccessRepelAttacker
    // {Def InterruptGuard, Att InterruptRepelled}). Link's own guard is GuardSuccess (RepelledEnemyDefault, Peahat,
    // Tektite, Bari override its Att to bounce off Link's shield); a Stalfos' shield is GuardSuccessRepelAttacker
    // (Link's sword bounces off it).
    t.guard_words.defender = kGuardSuccess;
    t.guard_words.copy = kGuardSuccessRepelAttacker;
    return t;
}

// sweep-fix-b1 (row B1's first strike: the old PVP_HIT 242 of a native attacker took 2 for a Kokiri Sword slash):
// the life a native attacker's old melee 242 takes on the victim, the weapon's own count (WeaponCount) as path B's
// strikes take it, instead of the 242 table's fixed amount (CoopPvp::AmountOf: sword 2, hammer 4). Only a sword
// 242 with a blade or stick in hand, or a hammer 242 with the hammer: the 242 says only its cause. Nothing: the
// table's amount stays (a weapon our tables do not name, an item cause).
inline std::optional<std::int32_t> LegacyMeleeAmount(const Tables& t, std::uint32_t weapon, std::uint8_t cause) {
    const bool hammer = weapon == kWeaponHammer;
    if (cause == static_cast<std::uint8_t>(proto::DamageCause::sword) && hammer) return std::nullopt;
    if (cause == static_cast<std::uint8_t>(proto::DamageCause::hammer) && !hammer) return std::nullopt;
    if (cause != static_cast<std::uint8_t>(proto::DamageCause::sword) &&
        cause != static_cast<std::uint8_t>(proto::DamageCause::hammer)) {
        return std::nullopt;
    }
    return WeaponCount(t, weapon);
}

// Path B takes life once its tables have the weapons (CountPathB: the game's own count where no kind row is
// named). The victim then drops a native attacker's old PVP_HIT (242) of an item kind once a strike of that kind
// is seen (CoopPvpNativeGame::DropsLegacy, LegacyLedger), so no hit counts twice (proof 9); since gap 8 every item
// has its strike: shots and blasts name their made object, Din's Fire is a cast (StrikeSource).
inline bool PathBLive(const Tables& t) { return !t.base_attack.empty(); }

// The glue's switch (LICHII_COOP_PVP_NATIVE, row 309): on unless set to 0 or off (any case). Before row 309 it was
// off unless 1; "1" still means on.
inline bool GlueOn(const char* v) {
    if (v == nullptr) return true;
    const std::string_view s(v);
    if (s == "0") return false;
    if (s.size() == 3 && (s[0] == 'o' || s[0] == 'O') && (s[1] == 'f' || s[1] == 'F') && (s[2] == 'f' || s[2] == 'F'))
        return false;
    return true;
}

// --- One hit path per item (gap 8): the old PVP_HIT 242 per item kind ---

// The item kind an old 242 cause names, and a strike's item kind: the 242 of a kind is dropped only once a strike
// of THAT kind came from that player, and not sent once a strike of that kind was answered (review-b213-1: per
// source was too coarse; a seed seen natively dropped the boomerang's 242 too). So an item whose hits on a copy are
// never seen natively (U: a bomb's blast may be an actor of its own) keeps today's PvP instead of losing it. The
// arrows of every element are one kind (one actor, NormalArrow; the element only changes the amount), the sword
// and the hammer are one (melee: our Link's own record, PvpSource::sword). Unknown, killed and reflected are no
// item of a player's: none.
enum class LegacyKey : std::uint8_t { melee, arrow, seed, nut, boomerang, hookshot, bomb, magic };
inline constexpr std::size_t kLegacyKeys = 8;

inline std::optional<LegacyKey> KeyOfCause(std::uint8_t cause) {
    using C = proto::DamageCause;
    switch (static_cast<C>(cause)) {
        case C::sword: case C::hammer: return LegacyKey::melee;
        case C::arrow: case C::fire_arrow: case C::ice_arrow: case C::light_arrow: return LegacyKey::arrow;
        case C::seed: return LegacyKey::seed;
        case C::nut: return LegacyKey::nut;
        case C::boomerang: return LegacyKey::boomerang;
        case C::hookshot: return LegacyKey::hookshot;
        case C::bomb: return LegacyKey::bomb;
        case C::magic: return LegacyKey::magic;
        default: return std::nullopt;
    }
}
inline bool LegacyCovered(std::uint8_t cause) { return KeyOfCause(cause).has_value(); }

// A strike's item kind: the sword source is melee, `other` (a cast) is magic; a shot or blast is its object's
// kind (`object_cause`: the cause of the made object's actor, CoopProjectiles::CauseOf; nothing: not known, no key).
inline std::optional<LegacyKey> KeyOfStrike(proto::PvpSource source, std::optional<std::uint8_t> object_cause) {
    switch (source) {
        case proto::PvpSource::sword: return LegacyKey::melee;
        case proto::PvpSource::other: return LegacyKey::magic;
        case proto::PvpSource::shot:
        case proto::PvpSource::blast: return object_cause ? KeyOfCause(*object_cause) : std::nullopt;
        default: return std::nullopt;
    }
}

// Both sides of the 242 hand-over for one connection. The victim notes each kind a player struck us with
// (Struck); the attacker notes each strike it sent (Sent: victim, seq, kind) and, when the victim answers that
// seq (Answered), that the victim judges that kind natively. Reset on a new connection (seq starts again at 1, so
// an old entry must never match a new answer: review-b213-1), Forget when a player leaves or joins.
// Row 388: how long after a 242 took life the same swing's strike may still come (both leave the attacker's game in
// the same frames; one trip apart at most, as kStrikeLateUs bounds a strike's way).
inline constexpr std::uint64_t kLegacyPairUs = 1'000'000;

class LegacyLedger {
public:
    static constexpr std::size_t kSent = 64;

    // True the first time player `attacker` struck us with `key` (logged).
    bool Struck(std::uint8_t attacker, LegacyKey key) { return Set(struck_, attacker, key); }
    void Sent(std::uint8_t victim, std::uint32_t seq, LegacyKey key) {
        if (victim == 0 || victim > proto::kMaxPlayers) return;
        sent_.push_back(SentStrike{victim, seq, key});
        while (sent_.size() > kSent) sent_.pop_front();
    }
    // The kind of our strike `seq` to `victim` when it is newly known to judge it natively, else nothing.
    std::optional<LegacyKey> Answered(std::uint8_t victim, std::uint32_t seq) {
        for (const auto& e : sent_) {
            if (e.victim == victim && e.seq == seq) {
                if (Set(answered_, victim, e.key)) return e.key;
                return std::nullopt;
            }
        }
        return std::nullopt;
    }
    bool Drops(std::uint8_t attacker, std::uint8_t cause) const { return Has(struck_, attacker, cause); }
    // Row 388: our game took `amount` for player `attacker`'s old PVP_HIT of `cause` (the victim side, before its
    // first strike of that kind was seen). The same swing's strike settles it (SettleTaken) instead of taking again:
    // the cross-path guard that the shared 800 ms mercy was, without any invincible time.
    void Took(std::uint8_t attacker, std::uint8_t cause, std::int32_t amount, std::uint64_t now_us) {
        const auto key = KeyOfCause(cause);
        if (!key || attacker == 0 || attacker > proto::kMaxPlayers || amount <= 0) return;
        taken_[attacker][static_cast<std::size_t>(*key)] = {amount, now_us == 0 ? 1 : now_us};
    }
    // The life a 242 of `attacker` and `key` took no longer than kLegacyPairUs ago (taken off), else nothing.
    std::optional<std::int32_t> SettleTaken(std::uint8_t attacker, LegacyKey key, std::uint64_t now_us) {
        if (attacker == 0 || attacker > proto::kMaxPlayers) return std::nullopt;
        LegacyTake& t = taken_[attacker][static_cast<std::size_t>(key)];
        const bool fresh = t.at_us != 0 && now_us >= t.at_us && now_us - t.at_us <= kLegacyPairUs;
        const std::int32_t amount = t.amount;
        t = {};
        if (!fresh) return std::nullopt;
        return amount;
    }
    bool Judges(std::uint8_t victim, std::uint8_t cause) const { return Has(answered_, victim, cause); }
    void Forget(std::uint8_t player) {
        if (player == 0 || player > proto::kMaxPlayers) return;
        struck_[player] = 0;
        answered_[player] = 0;
        taken_[player] = {};
        std::erase_if(sent_, [player](const SentStrike& e) { return e.victim == player; });
    }
    void Reset() {
        struck_.fill(0);
        answered_.fill(0);
        sent_.clear();
        taken_ = {};
    }
    std::size_t SentSize() const { return sent_.size(); }

private:
    struct SentStrike {
        std::uint8_t victim = 0;
        std::uint32_t seq = 0;
        LegacyKey key = LegacyKey::melee;
    };
    using Bits = std::array<std::uint8_t, proto::kMaxPlayers + 1>;  // per player: bit per LegacyKey
    static bool Set(Bits& bits, std::uint8_t player, LegacyKey key) {
        if (player == 0 || player > proto::kMaxPlayers) return false;
        const auto bit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(key));
        const bool fresh = (bits[player] & bit) == 0;
        bits[player] = static_cast<std::uint8_t>(bits[player] | bit);
        return fresh;
    }
    static bool Has(const Bits& bits, std::uint8_t player, std::uint8_t cause) {
        const auto key = KeyOfCause(cause);
        if (!key || player == 0 || player > proto::kMaxPlayers) return false;
        return (bits[player] & (1u << static_cast<unsigned>(*key))) != 0;
    }
    Bits struck_{};
    Bits answered_{};
    std::deque<SentStrike> sent_;
    struct LegacyTake {
        std::int32_t amount = 0;
        std::uint64_t at_us = 0;  // 0: none waiting
    };
    std::array<std::array<LegacyTake, kLegacyKeys>, proto::kMaxPlayers + 1> taken_{};
};

// Our Link guards toward the attacker (path B, 5.3; gap 5 of reports/pvp-study.md): the game's own rule for a
// Link, read from main and the romfs (reports/pvp-guard.md):
// - The guard state is the game's: EquipmentUser +0x13a0 bit 5. The EquipmentUser's frame step clears it
//   (main+0x20f430) and sets it (main+0x20f5e8, its only setter) when the shield in hand slot 4 is up (its component
//   +0x3c8 state 1) and the command playing in ANY of the wearer's AS slots is a guard one (each slot's command
//   flags, main+0x20f6b4..0x20f78c): the upper-body slot that raises the shield while Link walks, strafes or
//   crouches counts as much as the main one. QueryTargetIsGuarding (main+0x2af2b30 -> main+0x2d0aae0) reads this
//   bit for the game's enemies. No shield, no guard, the game's way; every shield, child or adult, the same step.
// - The angle is the game's (DamageParameters/Player, romfs): GuardableAngleMaxDeg 120, an angle from Link's facing
//   (0-180, as BackwardAttackAngleMinDeg 150 in the same table), and IsGuardFailureAttackerBackward: an attacker
//   behind Link breaks the guard. Behind is from 150 degrees, or from 90 while Link is Z-targeting
//   (IsUseBackwardAtkAngleForToggle, BackwardAtkAngleMinDegForToggle 90; Player is the one table with them). So a
//   guard holds within 120 degrees of the facing, within 90 while Z-targeting.
// - The guard words not read (no Link this walk, PvP off): the main AS name's "guard" is the rule (the old one).
inline constexpr float kGuardableAngleMaxDeg = 120.0f;            // GuardableAngleMaxDeg
inline constexpr float kBackwardAttackAngleMinDeg = 150.0f;       // BackwardAttackAngleMinDeg
inline constexpr float kBackwardAtkAngleMinDegForToggle = 90.0f;  // BackwardAtkAngleMinDegForToggle
inline constexpr std::uint64_t kGuardWordsRead = std::uint64_t{1} << 63;  // CoopObjects::OurLinkGuardWords' read bit
inline constexpr unsigned kGuardWordsEuShift = 8;                  // the EquipmentUser word's place in the words
inline constexpr std::uint64_t kEuGuarding = std::uint64_t{1} << 5;  // EquipmentUser +0x13a0 bit 5

namespace detail {
inline bool HasWord(std::string_view name, std::string_view word) {
    for (std::size_t i = 0; i + word.size() <= name.size(); ++i) {
        bool same = true;
        for (std::size_t k = 0; k < word.size() && same; ++k) {
            char c = name[i + k];
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            same = c == word[k];
        }
        if (same) return true;
    }
    return false;
}
}  // namespace detail

// The old rule, kept for when the game's words are not read: a main AS name with "guard" (any case).
inline bool GuardAnim(std::string_view name) { return detail::HasWord(name, "guard"); }

// Link is Z-targeting: his main AS is one of the lock-on moves (LockOnWait, LockOnMove, CrouchLockOnMove, ...).
inline bool LockOnStance(std::string_view name) { return detail::HasWord(name, "lockon"); }

// The game's guard bit in CoopObjects::OurLinkGuardWords' packing; nullopt when the words were not read.
inline std::optional<bool> GameGuardBit(const std::optional<std::uint64_t>& words) {
    if (!words || (*words & kGuardWordsRead) == 0) return std::nullopt;
    return ((*words >> kGuardWordsEuShift) & kEuGuarding) != 0;
}

// Our Link's guard as the game has it this frame: its bit when read, else the old AS name rule.
inline bool GuardOn(const std::optional<std::uint64_t>& words, const std::optional<std::string_view>& main_anim) {
    if (const auto bit = GameGuardBit(words)) return *bit;
    return main_anim && GuardAnim(*main_anim);
}

// The widest angle from the facing a guard holds at (degrees): GuardableAngleMaxDeg, cut by the backward angle
// (IsGuardFailureAttackerBackward).
inline float GuardHalfDeg(bool lock_on) {
    return std::min(kGuardableAngleMaxDeg, lock_on ? kBackwardAtkAngleMinDegForToggle : kBackwardAttackAngleMinDeg);
}

// Link's facing on the ground: his rotation (x, y, z, w) turning +z (the game's forward), y dropped.
inline std::optional<std::array<float, 2>> FacingXZ(const proto::Quat& q) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(w)) return std::nullopt;
    // The rotation's third column: q (0, 0, 1) q*.
    const float fx = 2.0f * (x * z + w * y);
    const float fz = 1.0f - 2.0f * (x * x + y * y);
    const float len = std::sqrt(fx * fx + fz * fz);
    if (!(len > 1e-4f)) return std::nullopt;
    return std::array<float, 2>{fx / len, fz / len};
}

// `other` is less than `half_deg` off the facing (an attacker at exactly 90 degrees while Z-targeting is behind:
// the game's backward angle is a "MinDeg", it starts there).
inline bool FacesToward(const proto::Quat& rotation, const Vec3& self, const Vec3& other, float half_deg) {
    const auto f = FacingXZ(rotation);
    const float dx = other[0] - self[0], dz = other[2] - self[2];
    const float len = std::sqrt(dx * dx + dz * dz);
    if (!f || !(len > 1e-4f)) return false;
    const float cos = ((*f)[0] * dx + (*f)[1] * dz) / len;
    return cos > std::cos(half_deg * 3.14159265f / 180.0f) + 1e-6f;
}

inline bool Guarding(bool guard_on, bool lock_on, const std::optional<proto::Quat>& rotation, const Vec3& self,
                     const Vec3& attacker) {
    return guard_on && rotation && FacesToward(*rotation, self, attacker, GuardHalfDeg(lock_on));
}

// Whether our Link guarded toward a place, each frame over the last second (5.6, "a shield raised just before"):
// the attacker hit what its copy of us showed at `seen_us`, and our Link may have raised or lowered the shield
// since. Path B's rule, the same on both screens: the strike is guarded when our Link guards toward the attacker
// NOW (a blade never goes through a shield our own screen shows raised) or DID at `seen_us` (the attacker's
// game saw its blade meet the copy's raised shield, U6). So a shield raised up to kStrikeLateUs after the swing
// still guards: lag is paid by the attacker, never by a hit through a shield.
class GuardRing {
public:
    void Push(std::uint64_t t_us, bool guard_on, bool lock_on, const std::optional<proto::Quat>& rotation,
              const Vec3& at) {
        if (!states_.empty() && t_us < states_.back().t_us) states_.clear();  // a clock step: start again
        states_.push_back({t_us, guard_on && rotation.has_value(), lock_on, rotation.value_or(proto::Quat{}), at});
        while (!states_.empty() && t_us - states_.front().t_us > kRingUs) states_.pop_front();
    }
    void Clear() { states_.clear(); }
    // Our Link guarded toward `attacker` at the frame nearest `t_us` (within `slack_us`).
    bool Toward(std::uint64_t t_us, std::uint64_t slack_us, const Vec3& attacker) const {
        const State* best = nullptr;
        std::uint64_t best_gap = 0;
        for (const auto& st : states_) {
            const std::uint64_t gap = st.t_us > t_us ? st.t_us - t_us : t_us - st.t_us;
            if (gap <= slack_us && (best == nullptr || gap < best_gap)) {
                best = &st;
                best_gap = gap;
            }
        }
        return best != nullptr && best->guard &&
               FacesToward(best->rotation, best->at, attacker, GuardHalfDeg(best->lock_on));
    }

private:
    struct State {
        std::uint64_t t_us = 0;
        bool guard = false;
        bool lock_on = false;
        proto::Quat rotation{};
        Vec3 at{};
    };
    std::deque<State> states_;
};

// Path B's `guarding` for one strike: now, or when the attacker saw us.
inline bool GuardsStrike(bool guarding_now, const GuardRing& ring, const proto::PvpStrike& s) {
    return guarding_now || (Finite(s.from) && ring.Toward(s.seen_us, kOwnRingSlackUs, s.from));
}

// The attacker's side: a _Pvp copy's Life component took a new hit of our game's own (CoopHitReplay::MovesSince:
// the step's copy of the record it took last, Life+0x1b20.., moved to one that is not our own third-game replay's;
// +0x1b18 is the attacker's link id, never a hit id, replay-handle-0122). One watch per player number; a new actor (a re-make, a new scene)
// starts again without a strike.
class CopyHitWatch {
public:
    // True when `now` (the copy's Life: the print of its step's copy and our TakenId) shows a new hit of our game's own on
    // player `number`'s copy `actor`. `our_print`: the print of our last replay on it (Replayer::Print).
    bool Moved(std::uint8_t number, std::uint64_t actor, const CoopHitReplay::StepLook& now,
               std::uint64_t our_print) {
        auto [it, fresh] = last_.try_emplace(number, Last{actor, now});
        if (fresh || it->second.actor != actor) {
            it->second = Last{actor, now};
            return false;
        }
        const CoopHitReplay::StepLook before = std::exchange(it->second.look, now);
        return CoopHitReplay::MovesSince(before, now, our_print).own;
    }
    void Forget(std::uint8_t number) { last_.erase(number); }
    void Reset() { last_.clear(); }

private:
    struct Last {
        std::uint64_t actor = 0;
        CoopHitReplay::StepLook look;
    };
    std::map<std::uint8_t, Last> last_;
};

// --- The attacker's screen: the copy takes the hit as an enemy does, and never dies of it (gap 7) ---

// Before (5.1, review M1 of glue part 2) each _Pvp copy's Life was made invincible through the game's
// OneShotLifeSetInvincible list (main+0xb34800): no life fell, so the game played no hit reaction on the copy and
// the attacker saw his opponent stand through the slash until the victim's own pose came back a round trip later
// (gap 7 of reports/pvp-study.md). Now the copy's Life takes the hit as any enemy's does (flash, knockback,
// hit-stop, the game's own), and the module's hook in the game's Life step (patch 0007, hookshot's
// HOS_COOP_WORLD_LIFE_STEP) keeps it alive: a hit takes at most the copy's life less one, and a step with no hit
// gives the copy back its full life (a negative sum, which the hook writes as life before the game's step reads
// it: the step clamps a negative sum to 0, CoopActorEvents::HealInStep, review-b212-2). Its hearts were never the player's (the victim's game decides those), so no game ever sees a copy die,
// whatever hits it: our sword, a third game's replay, a fall. The pack keeps its death table ignoring every reason.

// What the Life step takes off a _Pvp copy whose life is `life` and whose full life is `full` (the most seen),
// for the frame's `sum`.
inline std::int32_t CopyLifeStep(std::int32_t life, std::int32_t sum, std::int32_t full) {
    if (sum > 0) return std::min(sum, std::max(0, life - 1));    // the hit and its reaction, never the death
    if (sum == 0 && life > 0 && full > life) return life - full;  // no hit: back to full (HealInStep writes it)
    return sum;                                                   // the game's own heal, or a life already 0
}

// The live _Pvp copies' Life components (both bodies of each player: the shown one and the parked twin or donor),
// published by the calc thread each frame and read by the game's Life step on its own thread. Lock-free: one
// writer, any readers.
class CopyLives {
public:
    static constexpr std::size_t kSlots = 2 * coop::protocol::kMaxPlayers;

    // The calc thread: these are the live copies' Life components now (0s skipped). A component that is no longer
    // live is forgotten with its full life; a new one starts with none (its next step reads it).
    void Publish(const std::vector<std::uint64_t>& live) {
        for (Slot& s : slots_) {
            const std::uint64_t c = s.component.load(std::memory_order_acquire);
            if (c != 0 && std::find(live.begin(), live.end(), c) == live.end()) {
                s.component.store(0, std::memory_order_release);
                s.full.store(0, std::memory_order_relaxed);
            }
        }
        for (const std::uint64_t c : live) {
            if (c == 0 || Find(c) != nullptr) continue;
            for (Slot& s : slots_) {
                if (s.component.load(std::memory_order_acquire) == 0) {
                    s.full.store(0, std::memory_order_relaxed);
                    s.component.store(c, std::memory_order_release);
                    break;
                }
            }
        }
    }
    // The game's Life step for `component` at `life`: the sum to take when it is a live copy's, else nothing.
    std::optional<std::int32_t> Step(std::uint64_t component, std::int32_t life, std::int32_t sum) {
        Slot* s = component != 0 ? Find(component) : nullptr;
        if (s == nullptr) return std::nullopt;
        std::int32_t full = s->full.load(std::memory_order_relaxed);
        while (life > full && !s->full.compare_exchange_weak(full, life, std::memory_order_relaxed)) {
        }
        return CopyLifeStep(life, sum, std::max(full, life));
    }
    bool Holds(std::uint64_t component) const { return component != 0 && Find(component) != nullptr; }
    void Reset() { Publish({}); }

private:
    struct Slot {
        std::atomic<std::uint64_t> component{0};
        std::atomic<std::int32_t> full{0};
    };
    Slot* Find(std::uint64_t c) const {
        for (Slot& s : slots_) {
            if (s.component.load(std::memory_order_acquire) == c) return &s;
        }
        return nullptr;
    }
    mutable std::array<Slot, kSlots> slots_{};
};

// The one table (coop_objects.cpp publishes, hookshot's Life step reads).
inline CopyLives& TheCopyLives() {
    static CopyLives lives;
    return lives;
}

// --- pvp-knockdown-2: a copy's hits are noted in its own Life step, never sampled by the walk ---
//
// Owner rc0130 f2ec4a382 (offline/owner-rc0130-f2ec-snap-0410 game-out-A, 91 "U2 record" lines). The game's incoming
// hit record (Life+0x240..) holds an attack for ONE frame: the Life step takes it (its copy at +0x1b20..), and the
// next step takes the emptied slot (attacker handle id 0xffffffff, kind words 0 0, +0x2b8 0x100, the strength word's
// intensity and weapon bytes 0), which keeps the last hit's places and its knock-back byte. Every one of the 27
// counted records in that log is followed by such a record with the same places bit for bit. The walk
// (CoopObjects' ReadPvpCopies) runs every two frames (coop_objects.cpp NoteOurLinkStepHit: "a walk every two
// frames"; the game steps at 60, "frame 16.7 ms"), so it read the attack itself for about half of the hits (27) and
// only the emptied slot for the other half (31 "our game counted 0" strikes with places of their own; strike 5 is the
// first spin of the fight and its emptied slot already holds the spin's knock-back byte, 0x0302 0000: the slot HAD
// the spin's record, we looked a frame late). A hit read that way went out with no count (the victim took a
// remembered one, KnownCounts), no kind and no intensity, so half of the finishers and spins could not knock down,
// and a second touch of one attack (a spin's: strikes 6/7, 41/42, 43/44) could not be told from a new swing.
// Row 230 found the same for our own Link ("the step sets and clears our Link's hit id inside one frame") and reads
// its hits in the Life step hook; the copies now do the same. The emptied slot is never a hit.
using CopyRecord = std::array<std::uint32_t, 0x98 / 4>;  // CoopHitReplay::Record (asserted in coop_objects.cpp)
inline constexpr std::size_t kCopyRecHandleId = 2;       // +0x248: the attacker handle's id (0xffffffff: none)
inline constexpr std::size_t kCopyRecKind = 4;           // +0x250, +0x254: the attack kind's first two words
inline constexpr std::size_t kCopyRecAttackId = 33;      // +0x2c4: the attack's own id (one per swing)
inline constexpr std::uint32_t kNoHandleIdWord = 0xffffffffu;
// Life+0x228: s32, the damage the game counted for this frame's hit (what the walk read before, "+0x228" in the U2
// lines). The step's sum (main+0x49dcb0) is this word plus Life+0x1350 and a stop's share (c_026.cpp L_710049dc80
// on), so the word itself is read: the same number as before.
inline constexpr std::uint64_t kCopyLifeHurt = 0x228;

// False for the emptied slot (no attacker, no attack kind): the step after a hit, never a hit.
inline bool RecordHasAttack(const CopyRecord& rec) {
    return rec[kCopyRecHandleId] != kNoHandleIdWord || rec[kCopyRecKind] != 0 || rec[kCopyRecKind + 1] != 0;
}

// One hit a _Pvp copy's Life step took, as the step had it.
struct CopyStepHit {
    std::uint64_t life = 0;      // the copy's Life component
    CopyRecord record{};         // the incoming record, whole (attack kind, places, strength word)
    std::int32_t sum = 0;        // the game's count for the hit (Life+0x228, kCopyLifeHurt), read in the step
    std::uint64_t attacker = 0;  // the actor the record's handle names (CoopHitReplay::ResolveAttacker), 0: none
    bool withheld = false;       // build-pvp-shield-block-p1: the step took 0 (the copy guards toward us)
};

// The copies' Life steps (game thread) note their hits here; the walk (present thread) takes them all.
class CopySteps {
public:
    static constexpr std::size_t kMaxWaiting = 64;                  // a stuck walk: the oldest go
    static constexpr std::size_t kMaxLives = 4 * CopyLives::kSlots;  // a bound on remembered prints, not a value

    // Game thread, every step of a copy's Life: true when the step took a new record that is not our replay's
    // (`print`: the Fingerprint of the step's copy, `replay_taken`: the step took a replay of ours, StepRan).
    // The first step seen of a Life is never a hit.
    bool Moved(std::uint64_t life, std::uint64_t print, bool replay_taken) {
        std::lock_guard lock(mutex_);
        if (prints_.size() >= kMaxLives && prints_.find(life) == prints_.end()) prints_.clear();
        const auto [it, fresh] = prints_.try_emplace(life, print);
        if (fresh) return false;
        const std::uint64_t before = std::exchange(it->second, print);
        return before != print && !replay_taken;
    }
    void Note(const CopyStepHit& hit) {
        std::lock_guard lock(mutex_);
        if (waiting_.size() >= kMaxWaiting) waiting_.pop_front();
        waiting_.push_back(hit);
    }
    std::deque<CopyStepHit> Take() {
        std::lock_guard lock(mutex_);
        return std::exchange(waiting_, {});
    }
    void Reset() {
        std::lock_guard lock(mutex_);
        prints_.clear();
        waiting_.clear();
    }

private:
    std::mutex mutex_;
    std::map<std::uint64_t, std::uint64_t> prints_;
    std::deque<CopyStepHit> waiting_;
};
inline CopySteps& TheCopySteps() {
    static CopySteps steps;
    return steps;
}

// fix-pvp-copy-drop-line-0144 (reports/rca-pvp-arrow-no-hit-0144.md, silent path b): a hit a _Pvp Life step took on
// a Life that is no player's SHOWN body (the parked twin's, or a copy gone since the step) is dropped by the walk, as
// before; now it is said. Every drop is counted, the line goes at most once a second (kEveryMs). Only the walk calls
// it, and only for a step hit it took: nothing runs when PvP is off or no copy was hit.
class DropNote {
public:
    static constexpr std::uint64_t kEveryMs = 1000;
    // Counts the drop; true when its line is due (the first one, or kEveryMs since the last line).
    bool Due(std::uint64_t now_ms) {
        ++dropped_;
        if (said_ && now_ms - said_ms_ < kEveryMs) return false;
        said_ = true;
        said_ms_ = now_ms;
        return true;
    }
    std::uint64_t Dropped() const { return dropped_; }

private:
    std::uint64_t dropped_ = 0;
    std::uint64_t said_ms_ = 0;
    bool said_ = false;
};

// --- Row 382: only the body a player is SHOWN as can be locked on to ---
//
// Owner (rc17s): "targeting players makes the camera go crazy". Root cause: a PvP player has two live _Pvp bodies
// (their real Player's twin and its _Pvp look donor), and the one not shown is parked 500 m above (a real Player,
// kNativeParkLift) or under (a donor or a hidden puppet, kHideDrop) their place. Both carried a valid attention
// sender (LockOn, AutoAim), so the game's lock-on stayed on whichever body it had picked: at every swap (any AS
// command that is not a stand-or-move one: a swing, a roll, the shield, their own Z-target) that body flew 500 m
// away and the lock-on camera turned after it, and back at the next swap. A plain _Pvp puppet hidden for a hide
// (their cutscene, another room) was the same: parked under the floor, still a target.
//
// The fix is the game's own valid switch of an attention sender, the run of the AI node
// OneShotAttentionSenderChangeValid (fable-puppet-pvp-2 U3, read again for row 382): main+0x6b9890(x0 sender =
// [actor+0x270]+0x160, w1 a reason bit, w2 bit 0: 1 clears the reason, 0 sets it). The sender's reasons are the u32
// at +0x38: 0 = valid. Only when it goes between 0 and not 0 does the game act: going not 0 clears bit 0 (valid) of
// the u16 at +0x20 of each of its client records (array +0x98, count +0x90, 0x90 bytes each), which is what the
// receiver's list and pick test (hos_coop_attention_pick.h); going 0 sets them again. The game's own 45 calls
// (every bl/b to main+0x6b9890 in main; no data slot holds it) each pass a constant reason: 0 (29 calls), 8 (14:
// main+0x2f96e94 .. 0x2f9b7cc, 0x31fa2b8, 0x31fa46c), 2 (main+0x295e74c) and 7 (main+0x2c1d0b4, set and cleared
// from a flag of its own, so it could undo a switch made with 7: review-c123-35). Ours is bit 31, which no game
// call uses, so we never clear a reason the game set, and the game never clears ours.
inline constexpr std::uint64_t kComponentAttentionSender = 0x160;  // component table -> the AttentionSender
inline constexpr std::uint64_t kSenderReasons = 0x38;              // u32 in the sender: 0 = valid
inline constexpr std::uint64_t kSenderChangeValid = 0x6b9890;      // main+
inline constexpr std::uint32_t kAimReason = 31;                    // our reason bit (no game call uses it)
// The reason bits the game's own calls pass (above), for the test that pins ours out of them.
inline constexpr std::array<std::uint32_t, 4> kGameAimReasons{0, 2, 7, 8};
inline constexpr unsigned kAimTries = 3;  // calls for one body and want before it is given up (logged)

class CopyAim {
public:
    struct Body {
        std::uint64_t actor = 0;
        std::uint64_t sender = 0;
        bool aim = false;           // wanted: a target (the shown body) or not (parked, hidden)
        std::uint32_t reasons = 0;  // the sender's reasons as read this frame
    };
    // Whether `b` already is as wanted: our reason clear for a target, set for one that is not.
    static bool AsWanted(const Body& b) { return ((b.reasons >> kAimReason) & 1u) == (b.aim ? 0u : 1u); }
    // The live _Pvp bodies this frame; the next one to switch, if any: the body shown is made a target FIRST, so the
    // lock can be handed to it (LockHandOverTo) before the body going out is taken out (round 3: B #212, the lock
    // stays on the player over a swap instead of letting go).
    std::optional<Body> Next(const std::vector<Body>& bodies) {
        for (auto it = tries_.begin(); it != tries_.end();) {
            const std::pair<std::uint64_t, bool> key = it->first;
            const auto live = std::find_if(bodies.begin(), bodies.end(), [&key](const Body& b) {
                return b.sender == key.first && b.aim == key.second && !AsWanted(b);
            });
            it = live == bodies.end() ? tries_.erase(it) : std::next(it);
        }
        for (const bool aim : {true, false}) {
            for (const Body& b : bodies) {
                if (b.actor == 0 || b.sender == 0 || b.aim != aim || AsWanted(b)) continue;
                const auto t = tries_.find({b.sender, b.aim});
                if (t != tries_.end() && t->second >= kAimTries) continue;  // given up: the glue logged it
                return b;
            }
        }
        return std::nullopt;
    }
    // A call was made for `b` (counted until the read shows it as wanted, which forgets it).
    void Called(const Body& b) { ++tries_[{b.sender, b.aim}]; }
    bool GivenUp(const Body& b) const {
        const auto it = tries_.find({b.sender, b.aim});
        return it != tries_.end() && it->second >= kAimTries;
    }
    // The call's arguments for `b`: (reason, w2) as the game's own node passes them.
    static std::uint64_t Flag(const Body& b) { return b.aim ? 1u : 0u; }
    void Reset() { tries_.clear(); }

private:
    std::map<std::pair<std::uint64_t, bool>, unsigned> tries_;
};

// --- Row 382 round 3: our lock-on goes with the player when their shown body swaps ---
//
// With only the switch above, a held lock let go at every swap (their swing, roll, shield; row 381's settle makes
// swaps more frequent): press Z again. The game keeps our Link's lock-on target in ONE place, the ActorLink at +0xb38
// of its lock-on (cursor) manager, the object at the global main+0x4e24b28 (its frame update main+0x20ffc0 is reached
// through main+0x20ffa0, a data slot at main+0x4b2a750; it resolves the link each frame, main+0x2100ac / 0x20e220,
// and checks the target's "LockOnCursorAsEnemy" tag on it, main+0x2108e0). The game's own write of a new lock target
// is main+0x211154: ActorLink::Set main+0x2bc440(x0 = manager + 0xb38, x1 = the actor, w2 = 0). Set stores the
// actor's u32 id ([actor + 0x18], main+0x2bc45c / 0x2bc4a0) at link + 0x10 (-1 = no target, the manager's test at
// main+0x210018) and its ref holder [actor + 0x1b0] at link + 0x8; a link that held another actor is released
// first (main+0x2bc620 -> main+0x20b6f0). So at a swap, once the body shown is a target again (CopyAim: in first),
// if our lock names the body going out, the glue calls that Set with the body shown, then takes the old one out:
// the camera keeps framing the player and never sees the body parked 500 m away.
inline constexpr std::uint64_t kCursorManagerSlot = 0x4e24b28;  // main+: -> the lock-on (cursor) manager
inline constexpr std::uint64_t kCursorLockLink = 0xb38;         // manager: the ActorLink of our lock-on target
inline constexpr std::uint64_t kLinkActorId = 0x10;             // ActorLink: u32 the actor's id (-1: none)
inline constexpr std::uint64_t kActorId = 0x18;                 // actor: u32 its id (what Set stores)
inline constexpr std::uint64_t kActorLinkSet = 0x2bc440;        // main+: ActorLink::Set(link, actor, u16 0)
inline constexpr std::uint32_t kNoLockId = 0xffffffffu;
inline constexpr unsigned kHandOverTries = 3;  // Set calls for one hand-over before it is given up (logged)

struct LockBody {
    std::uint64_t actor = 0;
    std::uint32_t id = kNoLockId;  // [actor + kActorId]
    std::uint8_t player = 0;       // whose body
    bool aim = false;              // CopyAim's want: the body shown at the player's place
    bool valid = false;            // its sender's reasons are all clear (the game's and ours): a target now
};
// The body to hand our lock to: when the lock (`lock_id`, the manager's link id) names a body that is not wanted as
// a target, the same player's shown body if it is a target now; else nothing (no lock, a lock on someone else, or
// the shown body not valid yet: the switch-on comes first).
inline std::optional<std::uint64_t> LockHandOverTo(std::uint32_t lock_id, const std::vector<LockBody>& bodies) {
    if (lock_id == kNoLockId) return std::nullopt;
    const auto held = std::find_if(bodies.begin(), bodies.end(),
                                   [lock_id](const LockBody& b) { return b.actor != 0 && b.id == lock_id; });
    if (held == bodies.end() || held->aim) return std::nullopt;
    for (const LockBody& b : bodies) {
        if (b.actor != 0 && b.actor != held->actor && b.player == held->player && b.aim && b.valid &&
            b.id != kNoLockId) {
            return b.actor;
        }
    }
    return std::nullopt;
}

// One new hit on a copy as the walk read it (the record words as CoopHitReplay::Record lays them out).
struct CopyHit {
    std::uint8_t victim = 0;
    RecordFrom from;
    proto::PvpKind kind{};
    std::int32_t amount = 0;  // Life +0x228: what our game counted (compared on the victim, never used)
    Vec3 at{};                // the record's hit place
    Vec3 attacker_at{};       // the record's attacker place (our Link)
    bool own_shot = false;    // a shot, blast or cast of ours (OwnShots::Find; its record is logged, U2)
    std::uint8_t cause = 0;   // a shot's or blast's item (OwnShots::Shot::cause), for the 242 ledger's kind
    std::uint32_t attack = 0;  // the record's +0x2c4: the attack's own id, one per swing (0: not known)
    bool withheld = false;     // build-pvp-shield-block-p1: its Life step showed no flinch (CopyStepHit::withheld)
};

// fix-pvp-shot-taken-for-sword-0144: a hit our Link is named for whose record says an arrow, a seed or the boomerang
// struck (the walk: CoopRogueItems::ShotCauseOfWord, StunKindOf) takes our newest such shot's made object and cause, so
// it goes as a shot, not as a sword strike (StrikeSource). True: named. Left as it was, a sword strike: a stun (the nut
// and the hook have their own rule), no such shot known (the codec's rule: a shot names its object), and a hit our game
// counted 0 for (a shot's 0 is a stun and takes nothing, a sword's 0 takes the weapon's count: CountPathB).
inline bool NameOurShot(CopyHit& hit, const std::optional<proto::ObjectId>& made, std::uint8_t cause) {
    if (!hit.from.our_link || hit.from.stun || hit.from.made || hit.amount <= 0 || !made) return false;
    hit.from.made = made;
    hit.cause = cause;
    return true;
}

// Row 388: whose a hit on a copy is when its attacker handle does not name our Link or a piece it holds. The
// record's attacker place (CoopHitReplay::kRecFrom) is the attacker actor's own place: in the owner's rc4 game every
// one of P2's 61 sword records on P1's copy held exactly P2's Link place (record 0xd2113f541ee1d8e0: -87.66 96.65
// 49.16, the game's player at -87.66 96.65 49.16). In the same game 64+ hits on that copy were "not ours" and never
// sent, while the old path saw P2's sword reach P1: the handle named an actor of the swing that is not slot 0's
// sword. Since row 383 a _Pvp copy is hit only by a player's attack layers (EnemyReceipt: no EnemyAttack), so a
// record whose attacker stood where our Link stands, and is not another player's copy or sword, is our hit.
inline constexpr float kOurPlaceM = 0.5f;  // our Link's walk-time place vs the record's (a frame's run, a little jitter)
inline bool OursByPlace(const Vec3& attacker_at, const std::optional<Vec3>& our_at, bool attacker_is_other_player) {
    if (attacker_is_other_player || !our_at || !Finite(attacker_at) || !Finite(*our_at)) return false;
    return Distance(attacker_at, *our_at) <= kOurPlaceM;
}

// The strike for one copy hit, or nothing when the record is not ours (5.4: an enemy's, another player's shot) or
// is a shot or blast whose made object our spawn sync did not name (the victim could not check it).
// `seen_us`/`copy_at`: the victim's sample our copy showed this frame (presence's shown pose).
inline std::optional<proto::PvpStrike> MakeStrike(const CopyHit& hit, std::uint8_t self, std::uint32_t seq,
                                                   std::uint64_t seen_us, const Vec3& copy_at) {
    const auto source = StrikeSource(hit.from, self);
    if (!source || hit.victim == 0 || hit.victim == self || hit.victim > proto::kMaxPlayers || seen_us == 0) {
        return std::nullopt;
    }
    if (!Finite(hit.at) || !Finite(hit.attacker_at) || !Finite(copy_at)) return std::nullopt;
    proto::PvpStrike s;
    // Row 379: a client's message carries 0 in its player field (proto::check_received, Sender::client); the server
    // writes our number in when it relays the strike. With our own number here Client::send refused every strike,
    // so no victim ever judged one (owner-final3: 46 strikes sent, 0 judged).
    s.player_number = proto::kPlayerSelf;
    s.victim = hit.victim;
    s.seq = seq;
    s.seen_us = seen_us;
    s.kind = hit.kind;
    s.amount = hit.from.stun ? 0 : std::clamp<std::int32_t>(hit.amount, 0, proto::kMaxPvpLife);
    s.source = *source;
    if (*source != proto::PvpSource::sword && hit.from.made) s.object = *hit.from.made;
    s.at = hit.at;
    s.copy_at = copy_at;
    s.from = hit.attacker_at;
    return s;
}

// rc14 A1 (owner rc14 PvP, offline/owner-rc14-snap-2048 game-out-A 11276-11550): every sword swing that landed on
// P2's copy left TWO records on its Life within one swing: the game's own hit (attacker named, our game counted 1,
// attack words 00060001 40040000) and, 32-46 ms later, an echo (attacker handle 0x0, word 2 0xffffffff, attack words
// 0, our game counted 0) that row 388's place rule credits to us. Both were sent: 24 strikes for ~13 swings, so the
// victim lost twice the life per swing (16 -> 0 in five). In OoT one swing hits once. The echo is a record our game
// counted 0 for, from the same attacker (our Link's sword, not a shot), on the same victim, within 150 ms of
// a hit our game counted; it is the same swing and never sent. A hit our game counted 0 with no counted one just
// before it (owner rc14 strikes 5 and 16: a new swing, 400+ ms on) is still a strike (row 388: every hit that lands).
//
// pvp-knockdown-2: that "echo" is the emptied slot the step takes the frame after a hit (RecordHasAttack: see
// CopySteps); it is no longer read as a hit at all, so the 150 ms window that told it apart is gone. What stays of
// one strike per swing is the game's own rule, by the game's own word: every attack has an id (the record's +0x2c4,
// kept at Life+0x1b94 and at the attacker's +0x1324, where the game's f_7100384a40 asks "did this attack hit
// already"; in the owner's rc0130 log it grows by 2 a swing: 0x2b3 CutS1, 0x2b5 CutS2, 0x2b9 CutS4). A record with
// the id of the attack that already struck this victim, for which our game counted nothing, is the same swing
// touching again (a spin sweeping through twice): not a second strike. A record our game counted is always a strike
// (the game's own count), and so is a NEW attack it counted 0 for (row 388: every swing that lands, no invincible
// frames in PvP; the victim takes the known count, sweep-fix-b1).
class SwingOnce {
public:
    // True: `hit` is the attack that already struck this victim, touching again (not sent). Call once per hit, in
    // order.
    bool Again(const CopyHit& hit) {
        // (A shot named by its record's word, NameOurShot, keeps its attack id as our Link's hits do: its second touch,
        // counted 0, has no object and would else be a second strike.)
        const bool shot = hit.from.made && (!hit.from.our_link || hit.from.stun);
        if (hit.victim == 0 || hit.victim > proto::kMaxPlayers || hit.own_shot || shot || hit.from.cast ||
            hit.from.blast || hit.attack == 0) {
            return false;
        }
        std::uint32_t& last = last_[hit.victim];
        if (hit.amount <= 0 && hit.attack == last) {
            return true;
        }
        last = hit.attack;
        return false;
    }
    void Forget(std::uint8_t victim) {
        if (victim <= proto::kMaxPlayers) last_[victim] = 0;
    }

private:
    std::array<std::uint32_t, proto::kMaxPlayers + 1> last_{};
};

// What a game that is not the victim does with a PVP_RESULT (5.4): a third game replays a landed kind on its copy
// of the victim (the game's own hit reaction; CopyLives keeps the copy alive); nothing for the other outcomes. The
// attacker plays nothing here: its recoil on a guard is the game's own, from the copy's guard word
// (build-pvp-guard-reaction-p3), and a withheld flinch is settled by SettleWithheld.
enum class ResultPlay : std::uint8_t { none, replay_on_copy };

inline ResultPlay PlayResult(const proto::PvpResult& r, std::uint8_t self) {
    if (self == 0 || r.player_number == self || r.player_number == 0) return ResultPlay::none;
    const bool landed = r.outcome == proto::PvpOutcome::taken || r.outcome == proto::PvpOutcome::guard_broken;
    if (r.attacker == self) return ResultPlay::none;
    return landed ? ResultPlay::replay_on_copy : ResultPlay::none;
}

// --- build-pvp-shield-block-p1 (reports/design-native-puppets-next.md PART 2): the block shows on every screen ---
//
// Gap 7 lets our game show our hit on a _Pvp copy at once, before the victim's word; nothing told our game that the
// copy's owner guards, so a blocked strike looked like a landed one here. Each game now sends its Link's guard state
// in PLAYER_SAMPLE component 12 (the game's guard bit + the Z-target stance). We keep it per copy (CopyGuards), read at
// the copy's SHOWN time (presence's pose time: the rule matches what we see), and a hit of our Link or our shot on a
// copy that guards toward us takes sum 0 in its Life step (no flinch; the strike still goes out with the game's count).
// The victim's game stays the only judge: its PVP_RESULT settles the withheld strike (SettleWithheld): guarded =
// nothing more (its block arrives by the pose, effect and sound streams), taken / guard_broken = the game's hit
// replayed on our copy now (ReplayOnCopy, as third games do).

// Each other player's guard, sample by sample (its server time, rotation and place). A state holds until the next
// sample (the sender sends on every change), so the lookup is the newest state at or before a time, and the trim
// keeps the one in force at the ring's start.
class CopyGuards {
public:
    void Push(std::uint8_t number, std::uint64_t t_us, std::uint8_t guard_state,
              const std::optional<proto::Quat>& rotation, const Vec3& at) {
        if (number == 0 || number > proto::kMaxPlayers) return;
        Copy& c = copies_[number];
        if (rotation) c.rotation = rotation;  // a sample without one keeps the last (presence's rotation_up_to)
        if (!c.states.empty() && t_us < c.states.back().t_us) c.states.clear();  // a clock step: start again
        const bool guard = (guard_state & proto::kGuardStateGuarding) != 0 && c.rotation.has_value();
        c.states.push_back({t_us, guard, (guard_state & proto::kGuardStateLockOn) != 0,
                            c.rotation.value_or(proto::Quat{}), at});
        while (c.states.size() > 1 && t_us - c.states[1].t_us > kRingUs) c.states.pop_front();
    }
    // Player `number`'s Link guarded toward `attacker` at `t_us` (the newest state at or before it).
    bool Toward(std::uint8_t number, std::uint64_t t_us, const Vec3& attacker) const {
        if (number == 0 || number > proto::kMaxPlayers) return false;
        const State* in_force = nullptr;
        for (const State& st : copies_[number].states) {
            if (st.t_us > t_us) break;
            in_force = &st;
        }
        return in_force != nullptr && in_force->guard &&
               FacesToward(in_force->rotation, in_force->at, attacker, GuardHalfDeg(in_force->lock_on));
    }
    bool Empty(std::uint8_t number) const {
        return number == 0 || number > proto::kMaxPlayers || copies_[number].states.empty();
    }
    // A scene change of that copy, its player leaving or joining: nothing of the last one.
    void Forget(std::uint8_t number) {
        if (number != 0 && number <= proto::kMaxPlayers) copies_[number] = {};
    }
    void Reset() { copies_ = {}; }

private:
    struct State {
        std::uint64_t t_us = 0;
        bool guard = false;
        bool lock_on = false;
        proto::Quat rotation{};
        Vec3 at{};
    };
    struct Copy {
        std::deque<State> states;
        std::optional<proto::Quat> rotation;
    };
    std::array<Copy, proto::kMaxPlayers + 1> copies_{};
};

// Our hit on player `number`'s copy shows no flinch: the copy, as we show it (`shown_us`, its pose's server time),
// guards toward our Link's place. An empty ring (an older peer, a late join before its first sample) never withholds.
inline bool WithholdsFlinch(const CopyGuards& guards, std::uint8_t number, std::uint64_t shown_us, const Vec3& our_at) {
    return shown_us != 0 && Finite(our_at) && guards.Toward(number, shown_us, our_at);
}

// The copies that guard toward us now, by player number (bit n): the present thread sets it each frame, the game's
// Life step (hookshot's LIFE_STEP) reads it. Lock-free: one writer, any readers.
class CopyGuardFlags {
public:
    void Set(std::uint32_t bits) { bits_.store(bits, std::memory_order_relaxed); }
    // build-pvp-guard-reaction-p3: the copies whose guard word our Life step writes (CopyWordBits).
    void SetWords(std::uint32_t bits) { words_.store(bits, std::memory_order_relaxed); }
    bool Word(std::uint8_t number) const {
        return number >= 1 && number <= proto::kMaxPlayers &&
               (words_.load(std::memory_order_relaxed) & (1u << number)) != 0;
    }
    bool AnyWord() const { return words_.load(std::memory_order_relaxed) != 0; }
    bool Guards(std::uint8_t number) const {
        return number >= 1 && number <= proto::kMaxPlayers &&
               (bits_.load(std::memory_order_relaxed) & (1u << number)) != 0;
    }

private:
    std::atomic<std::uint32_t> bits_{0};
    std::atomic<std::uint32_t> words_{0};
};
inline CopyGuardFlags& TheCopyGuardFlags() {
    static CopyGuardFlags flags;
    return flags;
}

// Our strikes whose flinch our copy did not show, by (victim, seq), until the victim answers. Bounded: an answer that
// never comes (a lost result) costs one entry until kWithheldMax newer ones push it out. Present thread only.
inline constexpr std::size_t kWithheldMax = 16;
class Withheld {
public:
    void Note(std::uint8_t victim, std::uint32_t seq) {
        if (entries_.size() >= kWithheldMax) entries_.pop_front();
        entries_.push_back({victim, seq});
    }
    // True once for a strike noted: it is taken off.
    bool Take(std::uint8_t victim, std::uint32_t seq) {
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->victim == victim && it->seq == seq) {
                entries_.erase(it);
                return true;
            }
        }
        return false;
    }
    void Forget(std::uint8_t victim) {
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                      [victim](const Entry& e) { return e.victim == victim; }),
                       entries_.end());
    }
    void Reset() { entries_.clear(); }
    std::size_t Size() const { return entries_.size(); }

private:
    struct Entry {
        std::uint8_t victim = 0;
        std::uint32_t seq = 0;
    };
    std::deque<Entry> entries_;
};

// What the attacker's game does with the victim's PVP_RESULT about our strike: `replay` (withheld, it landed:
// ReplayOnCopy now), `nothing` (withheld, it did not land: the block shows by the streams), `mismatch` (not withheld,
// guarded: we showed a hit the victim blocked, counted and logged; the flinch has played), `none` (not ours, or as
// before).
enum class WithheldSettle : std::uint8_t { none, replay, nothing, mismatch };
inline WithheldSettle SettleWithheld(Withheld& withheld, const proto::PvpResult& r, std::uint8_t self) {
    if (self == 0 || r.attacker != self || r.player_number == 0 || r.player_number == self) return WithheldSettle::none;
    const bool landed = r.outcome == proto::PvpOutcome::taken || r.outcome == proto::PvpOutcome::guard_broken;
    if (withheld.Take(r.player_number, r.seq)) return landed ? WithheldSettle::replay : WithheldSettle::nothing;
    return r.outcome == proto::PvpOutcome::guarded ? WithheldSettle::mismatch : WithheldSettle::none;
}

// design-pvp-nut-stun phase 3: what a PVP_RESULT about ANOTHER player (the attacker's game and every third game)
// does to the stun look on our copy of them: a nut's stun taken (taken, amount 0, the nut flash's kind words: the
// victim's path B answers a stun so, IsStunStrike) starts it for kStunMs; a damaging strike that landed on them ends
// it (their game ends the stun on the hit's flinch, coop_pvp_stun.h StunEnds). Our own results (we are the victim)
// are none: our look follows our own round.
// F1 (design appendix): `start_on_pose` = a boomerang's: the victim's game may have refused the round (its mercy, a
// carry), so the look shows only while the copy's pose is the paralysis pose (CoopColors::PlayerStuns on_pose).
enum class CopyStunLook : std::uint8_t { none, start, end, start_on_pose };
inline CopyStunLook CopyStunOf(const proto::PvpResult& r, std::uint8_t self) {
    if (self == 0 || r.player_number == self || r.player_number == 0) return CopyStunLook::none;
    if (r.outcome == proto::PvpOutcome::taken && r.amount == 0 && IsNutFlashWords(r.kind[0], r.kind[1])) {
        return CopyStunLook::start;
    }
    // Phase 4: the boomerang's taken hit may stun too (StunAfterHit): on the pose only (F1). (A hook's stun has no
    // words: the thrower's HookStunsSent starts it, F2.)
    if (r.outcome == proto::PvpOutcome::taken && r.amount > 0 &&
        StunKindOf(r.kind[0], r.kind[1]) == StunKind::boomerang) {
        return CopyStunLook::start_on_pose;
    }
    const bool landed = r.outcome == proto::PvpOutcome::taken || r.outcome == proto::PvpOutcome::guard_broken;
    return landed && r.amount > 0 ? CopyStunLook::end : CopyStunLook::none;
}

// --- design-owner5c-u10: one judge for a form's hit (the victim's game) ---
//
// Owner symptom 8d (owner5c 9624a0a0b): a form's hit shown on the attacker's screen did not always land on the victim.
// Two games judged one swing: the attacker's game (our form vs the victim's _Pvp copy: the copy's Life step took the hit
// and played the game's flinch) and the victim's (the former's Foe copy vs their real Link, later and coarser). Now the
// victim's game is the only judge: every other game's local form-vs-copy contact takes nothing (sum 0 in the copy's Life
// step: no flinch), and the flinch on its copy of the victim is the game's own hit replayed (ReplayOnCopy) when the
// victim's PVP_HURT for that former arrives, with the kind words of the contact that game zeroed (FormSwings).

// A late PVP_HURT for our form's hit (the form ended meanwhile) still replays this long after the form ended.
inline constexpr std::uint64_t kFormHurtLateUs = 3'000'000;
// A zeroed contact's kind words are the ones a PVP_HURT of that former on that victim replays for this long.
inline constexpr std::uint64_t kFormSwingKeepUs = 3'000'000;

// The newest zeroed form contact per (former, victim): former 0 is our own form, 1..kMaxPlayers another player's Foe.
// Present thread only (the walk notes, CoopPvpNativeGame's Frame reads).
class FormSwings {
public:
    enum class Source : std::uint8_t { contact, older, none };
    struct Found {
        proto::PvpKind kind{};
        Vec3 at{};
        Source source = Source::none;
    };
    void Note(std::uint8_t former, std::uint8_t victim, const proto::PvpKind& kind, const Vec3& at, std::uint64_t now_us) {
        if (former > proto::kMaxPlayers || victim == 0 || victim > proto::kMaxPlayers) return;
        Swing& s = swings_[former][victim];
        s.kind = kind;
        s.at = at;
        s.at_us = now_us == 0 ? 1 : now_us;
    }
    // The kind for a PVP_HURT of `former` on `victim` now: that pair's contact while fresh; else the former's newest
    // contact on any victim (any age, its kind words only); else none (kind 0).
    Found For(std::uint8_t former, std::uint8_t victim, std::uint64_t now_us) const {
        Found f;
        if (former > proto::kMaxPlayers || victim == 0 || victim > proto::kMaxPlayers) return f;
        const Swing& s = swings_[former][victim];
        if (s.at_us != 0 && now_us >= s.at_us && now_us - s.at_us <= kFormSwingKeepUs) {
            f.kind = s.kind;
            f.at = s.at;
            f.source = Source::contact;
            return f;
        }
        const Swing* newest = nullptr;
        for (const Swing& o : swings_[former]) {
            if (o.at_us != 0 && (newest == nullptr || o.at_us > newest->at_us)) newest = &o;
        }
        if (newest != nullptr) {
            f.kind = newest->kind;
            f.source = Source::older;
        }
        return f;
    }
    // A zeroed contact of `former` on `victim` is held (fresh).
    bool Holds(std::uint8_t former, std::uint8_t victim, std::uint64_t now_us) const {
        return For(former, victim, now_us).source == Source::contact;
    }
    // A player left or joined: nothing of theirs, as former or victim.
    void Forget(std::uint8_t player) {
        if (player == 0 || player > proto::kMaxPlayers) return;
        swings_[player] = {};
        for (auto& row : swings_) row[player] = {};
    }
    void Reset() { swings_ = {}; }

private:
    struct Swing {
        proto::PvpKind kind{};
        Vec3 at{};
        std::uint64_t at_us = 0;  // 0: none
    };
    std::array<std::array<Swing, proto::kMaxPlayers + 1>, proto::kMaxPlayers + 1> swings_{};
};

// A PVP_HURT received (`self` our number): replay the game's hit on our copy of the victim? Yes when it names a form's
// hit this game zeroed: our own (attacker == self) while we are formed, or within kFormHurtLateUs after our form
// ended (`form_ended_us`, 0 never) when a contact on that victim is held (`contact_held`) and our game has made no
// hit of its own on that victim's copy since the form ended (`own_hit_us`, our Link's or our shot's newest, 0 never:
// that hit's PVP_HURT names us too, and the game already flinched the copy for it); or a third game's, whose former we
// show as a Foe copy (`shows_foe_of_former`). Never our own hurt, a guarded one or one that took nothing.
inline bool ReplayFormHurt(const proto::PvpHurt& h, std::uint8_t self, bool formed_now, std::uint64_t form_ended_us,
                           bool shows_foe_of_former, std::uint64_t now_us, bool contact_held,
                           std::uint64_t own_hit_us) {
    if (self == 0 || h.player_number == self || h.player_number == 0 || h.player_number > proto::kMaxPlayers ||
        h.attacker == 0 || h.attacker > proto::kMaxPlayers || h.attacker == h.player_number) {
        return false;
    }
    if (h.amount <= 0 || (h.flags & proto::pvp_hurt::guarded) != 0) return false;
    if (h.attacker == self) {
        if (formed_now) return true;
        return form_ended_us != 0 && now_us >= form_ended_us && now_us - form_ended_us <= kFormHurtLateUs &&
               contact_held && (own_hit_us == 0 || own_hit_us < form_ended_us);
    }
    return shows_foe_of_former;
}

// Our form's swing was guarded by the victim (PVP_HURT guarded, attacker = us): said, no flinch replayed.
inline bool GuardedOurForm(const proto::PvpHurt& h, std::uint8_t self) {
    return self != 0 && h.attacker == self && h.player_number != self && h.player_number != 0 &&
           (h.flags & proto::pvp_hurt::guarded) != 0;
}

// --- build-pvp-guard-reaction-p3 (reports/design-native-puppets-next.md Changes 2026-12-14: PHASE 3 DESIGN and the
// design-native-puppets-next-p3-q DECISION): the game's own guard reaction on both Links ---
//
// For a strike that crossed the wire our module writes the game's own guard-type word on the Life the game would have
// written it on, and the game's own selectors play the rest. The guard type is the game's enum (name table
// main+0x3eeda90): 0 None, 1 GuardSuccessNoReaction, 2 GuardSuccessDodge, 3 GuardSuccess, 4 GuardSuccessRepelAttacker,
// 5 GuardBreak, 6 GuardJustSuccess, 7 GuardSuccessRestraintDodge, 8 GuardSuccessAttackCollide; 9 = not set (the Life
// step skips it: main+0x49d9a8). An attacker's Life step reads the DEFENDER's Life+0xf4 (main+0x49f950) and plays its
// own table's attacker verb for it; the defender plays its own table's defender verb.
// - Victim (our Link, the take-0 replay of a guarded strike): GuardSuccess (3) for one Life step. Default's row 3 =
//   Def InterruptGuard (the push and the clang), Att None (nothing for a Life reading our word as attacker).
// - Attacker (the copy that guards toward us): GuardSuccessRepelAttacker (4) while its shown guard faces us. Our
//   Link (no table of its own: Default) reads it in its own step: Att InterruptRepelled = the bounce off a Stalfos'
//   shield (romfs System/CombinationDataTableData/game__life__GuardReactionTable_Default).
// The game's writer of these words is not read: we restore what we found.
// (kLifeDefenderGuardType .. kGuardSuccessRepelAttacker: beside struct Tables, which names the two values.)

// A Life's defender word and its flag byte.
struct GuardWord {
    std::uint32_t type = kGuardTypeNotSet;
    std::uint8_t flags = 0;
    bool operator==(const GuardWord& o) const { return type == o.type && flags == o.flags; }
    bool operator!=(const GuardWord& o) const { return !(*this == o); }
};

// The words we write over what we found: the type, and the found flags with the defender bit set.
inline GuardWord ArmGuardWord(const GuardWord& found, std::uint32_t type) {
    return {type, static_cast<std::uint8_t>(found.flags | kDefenderWordBit)};
}

// One Life's words while we hold them: what we found (put back on release) and the Life they belong to. Only the type
// and the defender bit are ours: the flag byte's other bits stay the game's (read each step, never pinned or put back).
class HeldWord {
public:
    bool Held() const { return life_ != 0; }
    std::uint64_t Life() const { return life_; }
    const GuardWord& Saved() const { return saved_; }
    // Hold `life`'s words (what was found is saved the first time only); the words to write over `found`.
    GuardWord Hold(std::uint64_t life, const GuardWord& found, std::uint32_t type) {
        if (life_ != life) {
            life_ = life;
            saved_ = found;
        }
        return ArmGuardWord(found, type);
    }
    // Let go: the saved type and defender bit to put back over `found`, once; nothing when not held.
    std::optional<GuardWord> Release(const GuardWord& found) {
        if (life_ == 0) return std::nullopt;
        life_ = 0;
        return GuardWord{saved_.type, static_cast<std::uint8_t>((found.flags & ~kDefenderWordBit) |
                                                                (saved_.flags & kDefenderWordBit))};
    }
    // The Life is gone (a remade body, a new scene): nothing to put back.
    void Drop() { life_ = 0; }

private:
    std::uint64_t life_ = 0;
    GuardWord saved_{};
};

// What one Life step does with the words: `write` (first write of a hold), `keep` (held: write again only when the game
// changed them, `words` = ours), `restore` (put `words` back), `none`.
enum class WordStep : std::uint8_t { none, write, keep, restore };
struct WordAction {
    WordStep step = WordStep::none;
    GuardWord words{};
    std::uint32_t seq = 0;  // the victim's: the guarded strike's seq
};

// The victim's word on our Link: the present thread arms it per guarded strike (Arm), our Link's Life step writes it
// on its next step and puts back what it found on the step after (Step, the game's thread only). Disarm: PvP off,
// a scene change, a player gone: an armed word not yet written is dropped (a held one is still put back next step).
class OurGuardWord {
public:
    void Arm(std::uint32_t seq) { armed_.store(kArmed | seq, std::memory_order_relaxed); }
    void Disarm() { armed_.store(0, std::memory_order_relaxed); }
    bool Busy() const { return held_.Held() || armed_.load(std::memory_order_relaxed) != 0; }
    WordAction Step(std::uint64_t life, const GuardWord& found, std::uint32_t type) {
        if (life == 0) return {};
        if (held_.Held() && held_.Life() != life) held_.Drop();  // our Link's Life was remade: nothing to put back
        if (held_.Held()) {
            if (const auto saved = held_.Release(found)) return {WordStep::restore, *saved, seq_};
        }
        const std::uint64_t armed = armed_.exchange(0, std::memory_order_relaxed);
        if (armed == 0) return {};
        seq_ = static_cast<std::uint32_t>(armed);
        return {WordStep::write, held_.Hold(life, found, type), seq_};
    }

private:
    static constexpr std::uint64_t kArmed = std::uint64_t{1} << 32;
    std::atomic<std::uint64_t> armed_{0};
    HeldWord held_;
    std::uint32_t seq_ = 0;
};
inline OurGuardWord& TheOurGuardWord() {
    static OurGuardWord word;
    return word;
}

// The attacker's word on each copy, by player number: held while the copy's shown guard faces us (`toward`, the
// CopyGuardFlags word bit the present thread sets each frame), put back on the first step it does not (PvP off,
// a forget and a scene change clear the bit). A remade body drops the old hold. The game's thread only.
class CopyGuardWords {
public:
    WordAction Step(std::uint8_t number, std::uint64_t life, const GuardWord& found, bool toward, std::uint32_t type) {
        if (number == 0 || number > proto::kMaxPlayers || life == 0) return {};
        HeldWord& h = held_[number];
        if (h.Held() && h.Life() != life) h.Drop();
        if (toward) {
            const bool fresh = !h.Held();
            const GuardWord words = h.Hold(life, found, type);
            if (fresh) return {WordStep::write, words, 0};
            return found != words ? WordAction{WordStep::keep, words, 0} : WordAction{};
        }
        if (const auto saved = h.Release(found)) return {WordStep::restore, *saved, 0};
        return {};
    }
    bool AnyHeld() const {
        for (const HeldWord& h : held_) {
            if (h.Held()) return true;
        }
        return false;
    }
    const HeldWord& Of(std::uint8_t number) const { return held_[number <= proto::kMaxPlayers ? number : 0]; }

private:
    std::array<HeldWord, proto::kMaxPlayers + 1> held_{};
};
inline CopyGuardWords& TheCopyGuardWords() {
    static CopyGuardWords words;
    return words;
}

// The copies whose word we write this frame: those guarding toward us, never a formed player's Foe copy (`foe_copies`,
// bit n) and none while we are formed ourselves (forms keep their own path, design section 4.4).
inline std::uint32_t CopyWordBits(std::uint32_t guards, std::uint32_t foe_copies, bool we_formed) {
    return we_formed ? 0u : guards & ~foe_copies;
}

// The victim's word is armed for a guarded strike on our Link, never while we are formed.
inline bool ArmsVictimWord(proto::PvpOutcome outcome, bool we_formed) {
    return outcome == proto::PvpOutcome::guarded && !we_formed;
}

}  // namespace CoopPvpNative

