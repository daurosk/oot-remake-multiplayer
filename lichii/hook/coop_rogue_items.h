// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue): item upgrades (design-rogue-item-upgrades-0144, phase P1a), the pure rules.
// An item row of the ONE arsenal table (coop_rogue_arsenal.h, Kind::item) acts on the hits of its item with the game's
// own pieces, in a fixed order: SCALE (the hit's sum, the hitter's Life step) -> MAKE (Item_Bomb set off at the hit
// place through the Runner's make path) -> COND (the game's own bad condition on the struck enemy, its owner's game).
// No emulator code: tests/lichii/rogue_items_test.cpp. The game's side is coop_rogue_items_game.h.
//
// - Attribute: which of OUR items made a hit. A hit whose attacker is one of our shots takes the item of its
//   DamageCause (bomb and bombchu: bombs; every arrow: bow); a hit of our Link (or a piece he holds) takes the held
//   weapon (Hammer, Stick, else a sword); a spin is the strength word 0x03020302. A Runner-made actor's hit is never an
//   item hit (no blast chains), and only an enemy is a target (never a player, a _Pvp copy or a form).
// - Gate: chance(level) by a seeded roll (run seed, player, enemy life, hit frame); COND at most once per enemy per
//   kCondCooldownMs and never while that condition is active; MAKE at most once a shot (a spin: one enemy each up to
//   the row's count) and after the row's own cooldown.
// - Effects: the owned rows of an item in block order (scale, make, cond); one element per item (the roll's rule, P1b).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_rogue_arsenal.h"

namespace CoopRogueItems {

using Row = CoopRogueArsenal::Row;
using Item = CoopRogueArsenal::Item;
using HitBlock = CoopRogueArsenal::HitBlock;
using Vec3 = std::array<float, 3>;

inline constexpr std::uint32_t kSpinStrength = 0x03020302;  // the record's +0x2d0 word of a spin (design fact 7)
// design-rogue-weapon-upgrades-0144 W3: the strength word's +0x2d1 intensity and +0x2d2 knock-back tell the strikes
// apart; +0x2d0 (the weapon's kind) is masked off. Finisher = Strong + Normal, spin = Strong + Strong.
inline constexpr std::uint32_t kStrikeMask = 0x00ffff00;
inline constexpr std::uint32_t kFinisherWord = 0x00010300;
inline constexpr std::uint32_t kSpinWord = 0x00020300;
constexpr bool IsSpin(std::uint32_t word) { return (word & kStrikeMask) == kSpinWord; }
constexpr bool IsFinisher(std::uint32_t word) { return (word & kStrikeMask) == kFinisherWord; }
static_assert(IsSpin(kSpinStrength) && IsFinisher(0x03010302) && !IsSpin(0x03010302) && !IsFinisher(0x03010102));
inline constexpr std::uint64_t kCondCooldownMs = 3000;      // design 4.1 CHOICE
// CHOICE (P1a builder): the hits of one spin land within this of each other; a sword hit later is a new spin.
inline constexpr std::uint64_t kSpinGapMs = 700;
// CHOICE (P1a builder): a shot's MAKE count is kept this long after its last hit (a shot lives 1.5 s in OwnShots).
inline constexpr std::uint64_t kShotKeepMs = 5000;
// CHOICE (design-rogue-weapon-upgrades-0144 W8): a hammer / stick / plain sword swing's enemies share one MAKE key; a
// hit later than this after the swing's last hit is a new swing (two blows 600 ms apart: two keys).
inline constexpr std::uint64_t kSwingGapMs = 300;

// rca-frost-real-hit-0144 cause 1: the game names our LINK (not the shot) as the attacker of his arrow's, seed's and
// nut's hits, so OwnShots finds nothing for them. The record's strength word's low byte (+0x2d0, the attack's kind)
// says what struck: a blade 02, an arrow 06 (DamageCause 2), a seed 0e (6), a nut 01 (8). Any other byte: nothing (the
// hit stays the held weapon's).
inline constexpr std::uint8_t kStrikeBlade = 0x02, kStrikeArrow = 0x06, kStrikeSeed = 0x0e, kStrikeNut = 0x01;
std::optional<std::uint8_t> ShotCauseOfWord(std::uint32_t strength);
// The boomerang's byte is in no log: its kind words (record +0x250, CoopPvpNative::StunKindOf's) name it (cause 9).
inline constexpr std::uint32_t kBoomerangKind0 = 0x00000001, kBoomerangKind1 = 0x00000100;
inline constexpr std::uint8_t kCauseBoomerang = 9;
constexpr bool IsBoomerangKind(std::uint32_t kind0, std::uint32_t kind1) {
    return kind0 == kBoomerangKind0 && kind1 == kBoomerangKind1;
}
// The MAKE key of a shot told by its word (its attacker is our Link, the same for every shot): the address of our
// newest shot of that item ('newest', 0: none known), else the hit's time, apart from a shot's address (below 2^48)
// and a held weapon's keys (1..3 << 60). Two arrows are two keys; one arrow's hits on several enemies share one.
inline constexpr std::uint64_t kHitTimeKey = 4ull << 60;
constexpr std::uint64_t ShotKey(std::uint64_t newest, std::uint64_t at_ms) {
    return newest != 0 ? newest : kHitTimeKey | (at_ms & ((1ull << 60) - 1));
}
// The DamageCauses of the item 'cause' names (an arrow: 2..5), as a bit mask (bit c: cause c).
std::uint32_t CauseMaskOf(std::uint8_t cause);

// The weapon ids of CoopPvpNative::WeaponOf (coop_pvp_native.h WeaponId; asserted equal in coop_rogue_items_game.cpp).
inline constexpr std::uint32_t kWeaponNone = 0, kWeaponKokiri = 1, kWeaponBroken = 5, kWeaponHammer = 6,
                               kWeaponStick = 7;
static_assert(kWeaponKokiri == CoopRogueArsenal::kHeldKokiri && kWeaponBroken == CoopRogueArsenal::kHeldBroken,
              "coop_rogue_arsenal.h's held-weapon ids are these");

// The item of one of our shots' DamageCause (coop/protocol objects.hpp: sword 1, arrow 2, fire 3, ice 4, light 5,
// seed 6, bomb 7 (bomb and bombchu), nut 8, boomerang 9, hookshot 10, hammer 11, magic 12 (Din's dome)).
Item ItemOfCause(std::uint8_t cause);
// The item of the weapon our Link holds (WeaponOf): Hammer, Stick, any sword; none: not known.
Item ItemOfWeapon(std::uint32_t weapon);
const char* NameOf(Item item);

// One hit as the Life step sees it.
struct Hit {
    bool runner_made = false;   // the attacker is an actor the Runner made (its Judge: not an item hit)
    bool target_enemy = false;  // the struck body is an enemy (Difficulty's kinds, or the enemy walk)
    std::optional<std::uint8_t> shot_cause;  // the attacker is one of our shots, of this DamageCause
    bool by_our_link = false;   // the attacker is our Link or a piece he holds
    std::uint32_t weapon = kWeaponNone;  // ... the weapon he holds (WeaponOf)
};
Item Attribute(const Hit& h);

// design-rogue-item-upgrades-0144 P4 (U2): a hit the game counts 0. The game's Life step keeps no counter of its takes,
// only a copy of the record it took last (Life+0x1b20, CoopHitReplay::TakenCopy; its Fingerprint is the "print"). A
// step whose print differs from the one last seen on that Life component took a new record; with the game's own sum
// of 0 that record is a ZERO TAKE: the hook's tip, a nut's flash, a strike on the raised shield, one Nayru's Love
// takes. Such hits never reach OnHit (the rogue Life step returns at sum <= 0).
constexpr bool IsZeroItem(Item item) {
    return item == Item::hookshot || item == Item::nuts || item == Item::shield || item == Item::nayrus_love;
}
class ZeroTakes {
public:
    static constexpr std::size_t kMaxLives = 256;  // more Life components seen: all forgotten (each learns again)
    // One Life step of the component 'life': 'print' its copy's Fingerprint (0 = CoopHitReplay::kNoPrint: not read,
    // nothing learned), 'sum' the game's own sum, 'replay' the step took a replay of ours (another player's hit). True
    // when the step took a new record that the game counts 0 and is none of our replays. The first look at a
    // component only learns its print.
    bool Took(std::uint64_t life, std::uint64_t print, std::int32_t sum, bool replay = false);
    void Clear() { prints_.clear(); }
    std::size_t Size() const { return prints_.size(); }
private:
    std::map<std::uint64_t, std::uint64_t> prints_;
};
// One zero take as the Life step sees it.
struct ZeroHit {
    bool on_our_link = false;     // the struck body is our Link (a guarded strike, or one Nayru's Love takes)
    bool attacker_enemy = false;  // ... and its attacker is a living enemy (the walk's)
    bool nayru_up = false;        // ... while our Link's Nayru's Love runs (the game's own timer)
    bool target_enemy = false;    // the struck body is an enemy
    std::optional<std::uint8_t> shot_cause;  // ... and the attacker is one of our shots of this DamageCause
};
// The zero-take item: the hookshot / nuts of a shot of ours on an enemy; the shield (Nayru's Love when it runs) of an
// enemy's strike on our Link. Anything else: none (a 0 hit of any other item stays as today, U5).
Item AttributeZero(const ZeroHit& h);

// A seeded roll: the same seed gives the same answer for the same hit.
std::uint64_t Seed(std::uint64_t run_seed, std::uint32_t player, std::uint64_t life, std::uint64_t frame);
// Percent 'chance' of 'seed' mixed with 'salt' (a row's place: each row rolls on its own). 100: always.
bool Roll(std::uint64_t seed, std::uint64_t salt, std::uint32_t chance);

// What a player owns of the item rows (levels 1..3), in arming order.
struct Owned {
    const Row* row = nullptr;
    int level = 1;
};
class Loadout {
public:
    enum class Armed : std::uint8_t { ok, unknown, not_item, not_live };
    // A live row (a pick), or any item row with 'dev' (the dev command: trial rows too). Armed already: the new level.
    Armed Arm(std::string_view id, int level, bool dev);
    void Disarm() { owned_.clear(); }
    bool Any() const { return !owned_.empty(); }
    int Level(std::string_view id) const;  // 0: not owned
    std::span<const Owned> All() const { return owned_; }
    std::string Show() const;  // "razor_boomerang 2, bomb_arrows 1"
private:
    std::vector<Owned> owned_;
};
// P4: whether an owned row acts on a zero-take item (IsZeroItem; only then the Life step hands its prints to ZeroTakes).
bool AnyZeroRow(std::span<const Owned> owned);

// design-rogue-weapon-upgrades-0144: what a hit was struck with beyond its item: the held weapon (WeaponOf; a named
// sword row covers only its own ids, CoopRogueArsenal::Covers) and the record's strength word (0: not read).
// W2: a hit of an actor a weapon row made (Item::effect) names that row's id in 'of'.
struct Blow {
    std::uint32_t weapon = kWeaponNone;
    std::uint32_t word = 0;
    std::string_view of{};
};
// Does a row cover a hit of 'item' held as 'weapon' (CoopRogueArsenal::Covers), or, an effect row (or a kit's bonus with
// an .of), a made actor of its .of row ('of': the hit's made row id)?
bool Covered(const Row& row, Item item, std::uint32_t weapon, std::string_view of = {});
// Does owned 'row' act on a hit of 'item' struck as 'blow'? Covered, and spin_only / finisher_only by the word.
bool Acts(const Row& row, Item item, Blow blow);

// The owned rows covering 'item' held as 'weapon' (an effect hit: of 'of'), in block order (scale, make, cond),
// arming order within a block.
std::vector<Owned> Effects(std::span<const Owned> owned, Item item, std::uint32_t weapon = kWeaponNone,
                           std::string_view of = {});

// design-element-fx-0152 phase 3: the element row a sword held as 'weapon' throws (the first owned one with an element
// and a condition), as its own hit would: the condition, its chance at the owned level. Nothing: no wave.
struct SwordWave {
    const Row* row = nullptr;
    std::uint32_t chance = 0;
};
std::optional<SwordWave> WaveOf(std::span<const Owned> owned, std::uint32_t weapon);

// SCALE: the sum after every owned scale row that acts on the blow (each in turn, CoopRogueEffects::Scaled's rounding:
// a positive sum stays at least 1; a sum of 0 stays 0, design U5). 'said': the rows that changed it.
// 'carry' (design-trial-hero-kits-0153): the hundredths of a life a kit's bonus row left over, put on its next hit: most
// plain hits take 1 or 2, where 110 % rounds to nothing at all (110 %: every tenth hit of 1 takes 2). None: rounded.
std::int32_t Scale(std::span<const Owned> owned, Item item, std::int32_t sum, std::vector<const Row*>* said = nullptr,
                   Blow blow = {}, std::uint32_t* carry = nullptr);
// design-cool-abilities-owner-request-0152 3: the owned effect rows' scale for weapon row 'of' in percent (100: none), for
// what that row does without a made actor's hit (a condition-only area's power: ember_heart on dins_ember).
std::uint32_t OfPct(std::span<const Owned> owned, std::string_view of);
// Whether a row covering 'item' held as 'weapon' asks the strength word (spin_only / finisher_only): the Life step
// reads it only then.
bool NeedsWord(std::span<const Owned> owned, Item item, std::uint32_t weapon);

// What a strike asks after SCALE: the make and cond rows whose roll came up (spin_only rows only on a spin,
// finisher_only rows only on a finisher).
struct Strike {
    struct Make {
        const Row* row = nullptr;
        int level = 1;
        std::uint32_t count = 1;
    };
    struct Cond {
        const Row* row = nullptr;
        int level = 1;
        int type = 0;
    };
    std::vector<Make> makes;
    std::vector<Cond> conds;
    bool Empty() const { return makes.empty() && conds.empty(); }
};
Strike Plan(std::span<const Owned> owned, Item item, Blow blow, std::uint64_t seed);
// Whether 'item' held as 'weapon' has any covering owned make or cond row (a strike worth handing to the calc thread).
bool Strikes(std::span<const Owned> owned, Item item, std::uint32_t weapon = kWeaponNone, std::string_view of = {});

// Where a make row's actors go: on the hit place, or (ring_dm) evenly round it, the first along +x.
std::vector<Vec3> Places(const Vec3& at, std::uint32_t count, std::uint32_t ring_dm);

// The spins of our sword: the key of the spin a sword hit at 'now_ms' belongs to (a new one after the gap).
// design-rogue-weapon-upgrades-0144 W8: one Spins per kind of strike (spins, finishers: kSpinGapMs; swings of the
// hammer, stick and a plain sword: kSwingGapMs), and Key is called only for hits of that kind.
class Spins {
public:
    explicit Spins(std::uint64_t gap_ms = kSpinGapMs) : gap_ms_(gap_ms) {}
    std::uint64_t Key(std::uint64_t now_ms);
    void Clear() { last_ms_ = 0; }
private:
    std::uint64_t gap_ms_ = kSpinGapMs;
    std::uint64_t seq_ = 0;
    std::uint64_t last_ms_ = 0;
};

class Gate {
public:
    // COND on 'life': false while that condition is 'active' or within kCondCooldownMs of the last start there, or of
    // the last call Held saw one of our conditions on it (the cooldown counts from the END: a stun of ~4.4 s outlasts
    // 3 s counted from its start, so a 100 % row could hold an enemy stunned for ever).
    bool Cond(std::uint64_t life, bool active, std::uint64_t now_ms);
    // Each call: for every enemy Cond started on, on(life) = nullopt (gone: forgotten), true (a condition of ours on:
    // its cooldown starts again now), false (off: forgotten once its cooldown is over). No entry: no read.
    template <typename OnFn>
    void Held(std::uint64_t now_ms, OnFn&& on) {
        for (auto it = cond_ms_.begin(); it != cond_ms_.end();) {
            const std::optional<bool> o = on(it->first);
            if (o && *o) it->second = now_ms;
            const bool keep = o && (*o || now_ms - it->second < kCondCooldownMs);
            it = keep ? std::next(it) : cond_ms_.erase(it);
        }
    }
    // MAKE of 'row' for 'shot' (a shot's address, or a spin's key): 'limit' makes a shot (a spin_only row: its count,
    // one enemy each; else 1), and 'cooldown_ms' since the row's last make (0: none).
    bool Make(std::string_view row, std::uint64_t shot, std::uint32_t limit, std::uint32_t cooldown_ms,
              std::uint64_t now_ms);
    void Clear();
private:
    std::map<std::uint64_t, std::uint64_t> cond_ms_;
    struct Uses {
        std::uint32_t n = 0;
        std::uint64_t last_ms = 0;
    };
    std::map<std::pair<std::string_view, std::uint64_t>, Uses> shots_;
    std::map<std::string_view, std::uint64_t> made_ms_;
};

// design-rogue-conditions-0144: the condition a cond row of type 'type' asks of one enemy, by that enemy's own setting
// (takes(t): true / false / nullopt unreadable, CoopStatus::Takes): the type itself if taken; else for Frozen the
// game's stun (6) if taken and the stun is proven (kStunLive: an unproven stun is never asked); else nothing (a
// refusal: no ask and no cooldown spent).
template <typename TakesFn>
std::optional<int> CondFor(int type, TakesFn&& takes) {
    if (takes(type) == std::optional<bool>(true)) return type;
    if (type == CoopCondProofs::kFrozen && CoopCondProofs::Live(CoopCondProofs::kStun) &&
        takes(CoopCondProofs::kStun) == std::optional<bool>(true)) {
        return CoopCondProofs::kStun;
    }
    return std::nullopt;
}

// design-rogue-stun-burn-0145 S1: one condition start's probe, call by call. The call that wrote the start request
// reads nothing (the game has not run its update yet: COND1 / COND6 printed act1=0 for starts that worked); frame 1 is
// the next call. At frame kFrames (or once the Condition component is gone) the act5 line; a start that is on then is
// watched until its condition ends (the "ended after <ms>" line), let go if the component goes or after kWatchMs.
struct CondWatch {
    static constexpr int kFrames = 5;
    static constexpr std::uint64_t kWatchMs = 30000;
    enum class Say : std::uint8_t { none, act5, ended, lost };
    std::uint64_t made_ms = 0;
    int frames = -1;        // -1: made in this call, nothing read yet
    bool first = false;     // this call is frame 1 (act1 is read here)
    bool watching = false;  // after act5: waiting for the end (the caller may clear it: a line not said)
    // One call: 'seen' = its Condition component read, 'on' = the condition's bit now.
    Say Next(bool seen, bool on, std::uint64_t now_ms) {
        first = false;
        if (frames < 0) {
            frames = 0;
            return Say::none;
        }
        if (watching) {
            if (seen && !on) return Say::ended;
            if (!seen || Ms(now_ms) > kWatchMs) return Say::lost;
            return Say::none;
        }
        first = ++frames == 1;
        if (frames < kFrames && seen) return Say::none;
        watching = seen && on;
        return Say::act5;
    }
    std::uint64_t Ms(std::uint64_t now_ms) const { return now_ms >= made_ms ? now_ms - made_ms : 0; }
};

// /rogue item <id> [1-3] | /rogue item off | /rogue cond <0-16> (dev switch only). Nothing for any other text (the
// effects' own /rogue command reads it then).
struct Command {
    enum class Kind : std::uint8_t { item, off, cond, bad };
    Kind kind = Kind::bad;
    std::string id;
    int level = 1;
    int type = 0;
};
std::optional<Command> ParseCommand(std::string_view text);
std::string Usage();

// fix-rogue-cond-walk-0144: a '/rogue cond' asked before the scene's main is known (the first rogue command of a
// process: Frame has not stored it yet) waits, step by step, while it keeps the rows busy; after kCondWaitSteps steps
// without main it is dropped ('no scene'). Main known: it runs at any count.
inline constexpr int kCondWaitSteps = 120;
enum class CondAsk : std::uint8_t { wait, run, give_up };
constexpr CondAsk CondAskStep(bool main_known, int waited) {
    if (main_known) return CondAsk::run;
    return waited < kCondWaitSteps ? CondAsk::wait : CondAsk::give_up;
}

}  // namespace CoopRogueItems
