// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue): the Effect Runner's pure rules (design-rogue-arsenal section 4.1, phase P0a).
// No emulator code: tests/lichii/rogue_effects_test.cpp. The game's side is coop_rogue_effects_game.h.
//
// - Runner: one timer per armed row. Fire(row, level) when the cooldown(level) has passed since the last fire; no
//   fire while our Link is downed, in an event, in a menu or in a load, and in an enemy form none of a row that
//   FiresInForm says no to (the timer is kept, not reset); a fire over LiveCap is skipped and its timer kept ready; a
//   scene swap re-arms it at a full cooldown.
// - Places: where a make row's actors go: 1.5 m in front of the nearest enemy within 12 m (on its side toward Link),
//   the next actors at the next enemies; with no enemy that near, 2 m ahead of Link's feet.
// - Attribution (design N3 / N4, REVIEW FIX 12-13): by the Life step's own hit record. A sum whose attacker is an
//   actor the Runner made is that fire's hit: on an enemy it takes the row's percent and counts; on our own Link it
//   is dropped (no self-damage) unless PvP is on. Any other sum (an enemy's hit in the same frames) is untouched.
// - ParseCommand: the dev command `/rogue effect <id> [level]` / `/rogue effect off` (LICHII_COOP_ROGUE_DEV=1);
//   P1a: `/rogue wave` stands in for a new wave (the hordes' director calls it in a run).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_rogue_arsenal.h"

namespace CoopRogueEffects {

using Vec3 = std::array<float, 3>;
using Row = CoopRogueArsenal::Row;

inline constexpr float kAimRangeM = 12.0f;  // the nearest enemy within this (design P0a)
inline constexpr float kInFrontM = 1.5f;    // ... the blast this far in front of it (design P0a)
inline constexpr float kAheadM = 2.0f;      // no enemy that near: this far ahead of Link's feet (design P0a)
inline constexpr float kSpreadM = 1.5f;     // CHOICE (P0a builder): more actors than enemies go this far to the side
inline constexpr std::size_t kCapAll = 12;  // design 4.1: 16 copy slots, 4 left for real arrows / bombs
inline constexpr float kRingM = 2.0f;       // Aim::ring: this far round Link (appendix A2 nut_burst)
inline constexpr float kOutM = 1.0f;        // CHOICE (P0b builder): Aim::toward_foe: this far from Link
// design-trial-cool-abilities-0152 P2 Aim::orbit: the circle (20 dm) and one turn's time (1 turn / 2 s).
inline constexpr float kOrbitM = 2.0f;
inline constexpr std::uint64_t kOrbitTurnMs = 2000;

// Design 4.1: live shared effect actors per player = max(1, 12 / max(1, players - 1)). Solo (1 player): 12.
std::size_t LiveCap(std::size_t players);
// design-trial-cool-abilities-0152 P2: how many more actors may be made now. 'live': all our made actors, 'orbit' of
// them circling us (Aim::orbit: never shared, the others draw their own (CircleCopies), and there as long as their row is armed, so they never take the
// shared cap's places from the other rows; all together stay within kCapAll, the copy slots).
constexpr std::size_t Room(std::size_t live, std::size_t orbit, std::size_t cap) {
    const std::size_t shared = live - std::min(orbit, live);
    return std::min(cap - std::min(shared, cap), kCapAll - std::min(live, kCapAll));
}

// design-rogue-core-p2-rows-0145 phase C: a row fires from our enemy form unless it needs Link's own body or items:
// an item row (Kind::item: Link's bow, bombs ... do not exist on a form) and a KEY row (Nayru's Ward: the game's key
// on Link's own effect user) rest; a SCALE row never fires (its numbers act in the Life step); MAKE rows and VITALS
// (mended into Link's life as outside a form: the forms' own Mirror shows it on the form) fire.
constexpr bool FiresInForm(const Row& row) {
    if (row.kind == CoopRogueArsenal::Kind::item) {
        return false;
    }
    // design-trial-cool-abilities-0152 4.4: an AREA row fires too, centred on the form (its look on Link skipped).
    return row.block == CoopRogueArsenal::Block::make || row.block == CoopRogueArsenal::Block::vitals ||
           row.block == CoopRogueArsenal::Block::area;
}

// fix-trial-perks-while-downed-0153: is our Link down? 'up': our own down but not out state (CoopDbno::OurLinkState) is
// up; a downed or spectating Link keeps a life of 1 (CoopDbno::kDownedLife), so his life alone does not say it. No life left
// (life <= 0; none: not read) is the game's own death: solo, or with down but not out off.
constexpr bool LinkDowned(bool up, std::optional<std::int32_t> life) { return !up || (life && *life <= 0); }

// What stops a fire (design 4.1); the timer is kept while any holds.
struct Hold {
    bool downed = false;   // LinkDowned: downed, spectating or dead
    bool event = false;
    bool menu = false;
    bool loading = false;  // no Link in the world: a load, the title
    bool in_form = false;  // our enemy form is on: not a blanket hold (phase C), each row asks FiresInForm
    // design-trial-cool-abilities-0152 P2: the fire's centre stood still this frame (Moved): a Row::moving_only row
    // waits (not a blanket hold).
    bool still = false;
    // fix-trial-spawns-powers-0152: the party's pause (CoopRogue::PartyHeld: a player picks a card): the world waits, so
    // nothing starts. Before, a ward picked ran out behind the pick screens (rc4: 'up 2000 ms', 'down', then the
    // pause's end) and the next came 14 s later.
    bool party = false;
    bool Any() const { return downed || event || menu || loading || party; }
    // Only the down holds (no event, menu or load with it).
    bool OnlyDowned() const { return downed && !event && !menu && !loading && !party; }
    bool Holds(const Row& row) const {
        return Any() || (in_form && !FiresInForm(row)) || (still && row.moving_only);
    }
};

// Phase C: where a fire starts and which way it faces: our Link's place and forward, in an enemy form the form
// actor's (none: in a form whose place could not be read: no fire this frame, the timers kept).
struct From {
    Vec3 at{};
    std::optional<float> yaw;
};
std::optional<From> FireFrom(bool in_form, const Vec3& link, std::optional<float> link_yaw,
                             const std::optional<Vec3>& form, std::optional<float> form_yaw);

struct Fire {
    const Row* row = nullptr;
    int level = 1;
    std::uint32_t count = 0;  // actors to make now (the row's count, cut to the room under the cap)
    std::uint32_t pct = 100;
};

// Appendix A1: 4 weapons / abilities a player; the Runner holds at most this many make rows at once (P1b).
inline constexpr std::size_t kMakeSlots = 4;

class Runner {
public:
    enum class Armed : std::uint8_t { ok, unknown, not_live, full };
    // Arms `id` at `level` (clamped to the row's levels) for our Link. P1b: every make row a player owns runs at once,
    // each on its own timer (P0a held one): a new row is added (it fires at the next Step; kMakeSlots at most, then
    // full); a row armed already takes the new level and its timer runs on. A make row that is live, or a trial row
    // (the dev command's proof run).
    Armed Arm(std::string_view id, int level);
    void Disarm();                     // every row
    void Disarm(std::string_view id);  // one row (a combo replaces its partners, P2)
    bool On() const { return !armed_.empty(); }
    // The first row armed (P0 callers) and its level.
    const Row* row() const { return armed_.empty() ? nullptr : armed_.front().row; }
    int level() const { return armed_.empty() ? 1 : armed_.front().level; }
    int Level(std::string_view id) const;  // 0: not armed
    // An armed row has a percent of its own on a frozen / stunned enemy (Row::frozen_pct, Row::stunned_pct).
    bool Wants(std::uint32_t Row::*pct) const;
    // P2: an armed row's cooldown at its level with Haste x Bloom (0: not armed); boomerang_orbit's touch gap.
    std::uint32_t Cooldown(std::string_view id) const;
    std::size_t Size() const { return armed_.size(); }
    std::string Show() const;              // "bomb_bloom 2, chu_pack 1" (none: empty)
    // A scene swap: every timer starts again at a full cooldown from `now_ms`.
    void Rearm(std::uint64_t now_ms);
    // P1a upgrades: the cooldown in thousandths (Zora's Haste x Kokiri Bloom) and more actors a fire (Kokiri Bloom).
    // P2 combos: our ward is up now (a Row::on_ward row fires only then), and it took a hit or went down (each
    // Row::on_ward_hit row fires at the next Step, its cooldown_ms the least gap).
    void SetWard(bool up) { ward_ = up; }
    void Poke();
    // design-trial-momentum-0153: 'burst': more actors a fire for a short time (Full Stride). Not on an Aim::orbit row:
    // its copies stay while it is armed, so a short one more would never go again.
    void Tune(std::uint32_t cooldown_permille, std::uint32_t extra, std::uint32_t burst = 0) {
        cooldown_permille_ = cooldown_permille == 0 ? 1000 : cooldown_permille;
        extra_ = extra;
        burst_ = burst;
    }
    // The fire due at `now_ms`, if any (one a Step: the rows take turns, so one row never starves another under the
    // cap). `live`: our made actors still live; `cap`: LiveCap. design-trial-cool-abilities-0152 4.4: at the cap a row
    // whose carrier starts a condition (CoopRogueArsenal::Carrier) still fires, count 0 (the make skipped, the condition
    // started: a row never fires nothing); any other row is skipped, its timer kept ready.
    // P2: 'orbit' of 'live' are Aim::orbit copies (Room). An Aim::orbit row's count is its whole circle, the copies
    // already there with it (the caller makes the missing ones), cut only to kCapAll.
    std::optional<Fire> Step(std::uint64_t now_ms, const Hold& hold, std::size_t live, std::size_t cap,
                             std::size_t orbit = 0);
    // fix-trial-powers-0152: the fire just given reached nobody (Waits): not spent, asked again kRetryMs later.
    static constexpr std::uint64_t kRetryMs = 200;   // CHOICE: the enemies are walked at most this often for it
    void Retry(std::string_view id, std::uint64_t now_ms);

private:
    struct Entry {
        const Row* row = nullptr;
        int level = 1;
        std::optional<std::uint64_t> last;  // the last fire (or re-arm); none: ready
        bool poked = false;                 // P2: an on_ward_hit row's fire is asked
    };
    std::vector<Entry> armed_;
    bool ward_ = false;
    std::size_t next_ = 0;  // the row asked first at the next Step
    std::uint32_t cooldown_permille_ = 1000;
    std::uint32_t extra_ = 0;
    std::uint32_t burst_ = 0;
};

// fix-trial-powers-0152: whether a due fire of 'row' waits for an enemy: one that would make nothing ('orders' 0) and
// whose area holds nobody ('in_area' 0) was spent on air (Frost Nova: 3.5 m, once in 10 s; 2 of the owner's 3 fires).
// Not a moving_only row (its look is the trail, twice a second), a ward's answer (its hit is now) or a circle (none
// missing).
constexpr bool Waits(const Row& row, std::size_t orders, std::size_t in_area) {
    return orders == 0 && in_area == 0 && !row.moving_only && !row.on_ward_hit &&
           row.aim != CoopRogueArsenal::Aim::orbit;
}

// Where `count` actors of a fire go (see above). `foes`: living enemies' places (any order); `facing_yaw`: Link's
// forward as atan2(x, z) (none: +z).
std::vector<Vec3> Places(const Vec3& link, std::optional<float> facing_yaw, const std::vector<Vec3>& foes,
                         std::uint32_t count);
// The index in `foes` of each place's enemy (-1: ahead of Link), same order as Places.
std::vector<int> Targets(const Vec3& link, const std::vector<Vec3>& foes, std::uint32_t count);
// design-trial-cool-abilities-0152 P1 (the AREA carrier, CoopRogueArsenal::Carrier): the enemies of a fire's area:
// their indices in `foes` within `radius_m` of `at` (the fire's centre: our Link, our form, or an item's hit place),
// nearest first (ties: list order), at most `most`; each once.
std::vector<int> AreaTargets(const Vec3& at, const std::vector<Vec3>& foes, float radius_m, std::uint32_t most);
// P1 the chu fuse (design F4: the chu's blast is proven whether it runs or not): a made Bombchu is set off (life 0) once
// it is within kChuFuseM of an enemy, or kChuFuseMs after it was made. `nearest_m`: the nearest living enemy (none: no
// enemy).
inline constexpr float kChuFuseM = 1.0f;
inline constexpr std::uint64_t kChuFuseMs = 3000;
constexpr bool ChuFuse(std::uint64_t made_ms_ago, std::optional<float> nearest_m) {
    return made_ms_ago >= kChuFuseMs || (nearest_m && *nearest_m <= kChuFuseM);
}

// One actor of a fire (P0b): where it is made, which way it faces (none: the create's own unturned), how long after
// the fire, and the index in `foes` it is aimed at (-1: none).
struct MakeOrder {
    Vec3 at{};
    std::optional<float> yaw;
    std::uint32_t delay_ms = 0;
    int target = -1;
    float phase = 0.0f;  // design-trial-cool-abilities-0152 P2 Aim::orbit: its place on the circle (OrbitAt)
};
// P2 Aim::orbit: a copy's place 'ms' after it was put at 'phase' (radians, as a yaw: 0 is +z) on the kOrbitM circle
// round 'centre', turning once every kOrbitTurnMs (the same way as a yaw grows).
Vec3 OrbitAt(const Vec3& centre, float phase, std::uint64_t ms);
// fix-trial-orbit-seen-0153: the circles as every screen sees them (design 4.2). Each game draws the other players'
// from what it knows already, no message of its own: their picks (MOD_DATA coop/rogue: the row's level, Kokiri Bloom's
// more copies), where it shows their body, and the session's clock ('ms' of OrbitAt, the owner's own circle too).
// The k-th of 'count' copies' phase: evenly round the circle.
constexpr float CirclePhase(std::uint32_t k, std::uint32_t count) {
    return count == 0 ? 0.0f : 6.28318530718f * static_cast<float>(k) / static_cast<float>(count);
}
// The clock's offset from this game's own (ms): kept while the session's estimate moves less than kClockSlackMs (the
// circle never shakes with it), else taken.
inline constexpr std::int64_t kClockSlackMs = 20;
constexpr std::int64_t ClockOffset(std::int64_t was, std::int64_t now) {
    return now - was > kClockSlackMs || was - now > kClockSlackMs ? now : was;
}
struct Circle {
    std::uint8_t player = 0;
    const Row* row = nullptr;
    std::uint32_t count = 0;
    bool operator==(const Circle&) const = default;
};
// Another player's circles from the live rows it owns (row, level) and Kokiri Bloom's 'extra' copies a fire. Rows of
// the model that hits nothing only: fairy_guardian's Obj_Fairy is a real fairy (made only when alone).
std::vector<Circle> CirclesOf(std::uint8_t player, const std::vector<std::pair<const Row*, int>>& owned,
                              std::uint32_t extra);
// The copies drawn here: at most 'most', every circle's first before any circle's second.
struct CircleCopy {
    std::uint8_t player = 0;
    const Row* row = nullptr;
    std::uint32_t k = 0;
    std::uint32_t count = 0;
};
inline constexpr std::size_t kOthersMost = 4;
// How many of them may be there beside our own Runner's 'own' actors: all together within kCapAll, so the director's
// other long-lived places stay free for the wave's enemies and the drops (a look never keeps an enemy from being made).
constexpr std::size_t OthersRoom(std::size_t own) {
    return std::min(kOthersMost, kCapAll - std::min(own, kCapAll));
}
std::vector<CircleCopy> CircleCopies(const std::vector<Circle>& circles, std::size_t most);
// P2 moving_only: the fire's centre moved from 'before' to 'now' this frame: along the ground at least kMovedLeastM
// (Link standing still is not), at most kMovedMostM (a warp or a load is not).
inline constexpr float kMovedLeastM = 0.005f;
inline constexpr float kMovedMostM = 1.0f;
bool Moved(const Vec3& before, const Vec3& now);
// P2 Row::look_gap_ms: a fire's look is started now (gap 0: every fire; none started yet: now).
constexpr bool LookDue(std::uint32_t gap_ms, std::optional<std::uint64_t> last_ms, std::uint64_t now_ms) {
    return gap_ms == 0 || !last_ms || now_ms - *last_ms >= gap_ms;
}
// P2 Row::touch_dm (boomerang_orbit): the enemies a row's orbiting copies touch now. Due: the indices in 'foes'
// ('keys': each enemy's actor, same order) within 'touch_m' of any of 'copies', each enemy at most once a 'gap_ms'
// (marked when given). Entries older than kForgetMs are forgotten (no growth over a run).
class Touches {
public:
    static constexpr std::uint64_t kForgetMs = 60000;
    std::vector<int> Due(const std::vector<Vec3>& copies, const std::vector<Vec3>& foes,
                         const std::vector<std::uint64_t>& keys, float touch_m, std::uint32_t gap_ms,
                         std::uint64_t now_ms);
    void Clear() { last_.clear(); }
    std::size_t Size() const { return last_.size(); }

private:
    std::map<std::uint64_t, std::uint64_t> last_;
};
// The actors of a fire of `row` (its Aim, lift and stagger; see coop_rogue_arsenal.h Aim).
std::vector<MakeOrder> Orders(const Row& row, const Vec3& link, std::optional<float> facing_yaw,
                          const std::vector<Vec3>& foes, std::uint32_t count);
// A turn about the up axis as the actor's 3x3 (row-major, as the create's argument and the rotation Link's facing is read from): its
// forward column (m[2], m[5], m[8]) is (sin yaw, 0, cos yaw), so atan2(m[2], m[8]) == yaw.
std::array<float, 9> YawMatrix(float yaw);

// A hit sum at `pct` percent, rounded to the nearest; a positive sum stays at least 1.
std::int32_t Scaled(std::int32_t sum, std::uint32_t pct);

struct Judged {
    enum class Why : std::uint8_t { not_ours, enemy_hit, self_dropped, pvp };
    Why why = Why::not_ours;
    std::int32_t sum = 0;    // what the game takes
    std::uint64_t fire = 0;  // enemy_hit / self_dropped: the fire whose actor hit
    bool shattered = false;  // enemy_hit on a frozen enemy at the row's frozen_pct (P2c shatter)
    bool stunned = false;    // enemy_hit on a stunned enemy at pct x the row's stunned_pct (P3 thunderclap)
};

class Attribution {
public:
    // `frozen_pct` (P2c shatter, Row::frozen_pct): its hit on a frozen enemy at that percent instead (0: pct always).
    // `stunned_pct` (P3 thunderclap, Row::stunned_pct): its hit on a stunned enemy at pct x that percent (0: pct).
    void Made(std::uint64_t actor, std::uint64_t fire, std::uint32_t pct, std::uint32_t frozen_pct = 0,
              std::uint32_t stunned_pct = 0);
    void Gone(std::uint64_t actor);
    void Clear() { made_.clear(); }
    bool Holds(std::uint64_t actor) const { return made_.count(actor) != 0; }
    std::size_t Size() const { return made_.size(); }
    // The Life step's sum on `life` whose record names `attacker` (0: none or unreadable). `frozen`: `life`'s enemy is
    // frozen now (CoopRogueCombos::Frozen), `stunned`: stunned now (CoopRogueCombos::Stunned).
    Judged Judge(std::uint64_t life, std::uint64_t attacker, std::int32_t sum, std::uint64_t our_link_life,
                 bool pvp, bool frozen = false, bool stunned = false) const;

private:
    struct Entry {
        std::uint64_t fire = 0;
        std::uint32_t pct = 100;
        std::uint32_t frozen_pct = 0;
        std::uint32_t stunned_pct = 0;
    };
    std::map<std::uint64_t, Entry> made_;
};

// /rogue in the chat (dev switch only). Nothing when the text is not /rogue ("/roguex" is chat).
struct Command {
    enum class Kind : std::uint8_t { show, effect, off, bad, wave };
    Kind kind = Kind::show;
    std::string id;  // effect
    int level = 1;   // effect: 1-5 (default 1)
};
std::optional<Command> ParseCommand(std::string_view text);
// The chat's answer for a command (and the Runner's arm result for an effect).
std::string Usage();

}  // namespace CoopRogueEffects
