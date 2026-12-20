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

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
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

// Design 4.1: live shared effect actors per player = max(1, 12 / max(1, players - 1)). Solo (1 player): 12.
std::size_t LiveCap(std::size_t players);

// design-rogue-core-p2-rows-0145 phase C: a row fires from our enemy form unless it needs Link's own body or items:
// an item row (Kind::item: Link's bow, bombs ... do not exist on a form) and a KEY row (Nayru's Ward: the game's key
// on Link's own effect user) rest; a SCALE row never fires (its numbers act in the Life step); MAKE rows and VITALS
// (mended into Link's life as outside a form: the forms' own Mirror shows it on the form) fire.
constexpr bool FiresInForm(const Row& row) {
    if (row.kind == CoopRogueArsenal::Kind::item) {
        return false;
    }
    return row.block == CoopRogueArsenal::Block::make || row.block == CoopRogueArsenal::Block::vitals;
}

// What stops a fire (design 4.1); the timer is kept while any holds.
struct Hold {
    bool downed = false;
    bool event = false;
    bool menu = false;
    bool loading = false;  // no Link in the world: a load, the title
    bool in_form = false;  // our enemy form is on: not a blanket hold (phase C), each row asks FiresInForm
    bool Any() const { return downed || event || menu || loading; }
    bool Holds(const Row& row) const { return Any() || (in_form && !FiresInForm(row)); }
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
    std::size_t Size() const { return armed_.size(); }
    std::string Show() const;              // "bomb_bloom 2, chu_pack 1" (none: empty)
    // A scene swap: every timer starts again at a full cooldown from `now_ms`.
    void Rearm(std::uint64_t now_ms);
    // P1a upgrades: the cooldown in thousandths (Zora's Haste x Kokiri Bloom) and more actors a fire (Kokiri Bloom).
    // P2 combos: our ward is up now (a Row::on_ward row fires only then), and it took a hit or went down (each
    // Row::on_ward_hit row fires at the next Step, its cooldown_ms the least gap).
    void SetWard(bool up) { ward_ = up; }
    void Poke();
    void Tune(std::uint32_t cooldown_permille, std::uint32_t extra) {
        cooldown_permille_ = cooldown_permille == 0 ? 1000 : cooldown_permille;
        extra_ = extra;
    }
    // The fire due at `now_ms`, if any (one a Step: the rows take turns, so one row never starves another under the
    // cap). `live`: our made actors still live; `cap`: LiveCap.
    std::optional<Fire> Step(std::uint64_t now_ms, const Hold& hold, std::size_t live, std::size_t cap);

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
};

// Where `count` actors of a fire go (see above). `foes`: living enemies' places (any order); `facing_yaw`: Link's
// forward as atan2(x, z) (none: +z).
std::vector<Vec3> Places(const Vec3& link, std::optional<float> facing_yaw, const std::vector<Vec3>& foes,
                         std::uint32_t count);
// The index in `foes` of each place's enemy (-1: ahead of Link), same order as Places.
std::vector<int> Targets(const Vec3& link, const std::vector<Vec3>& foes, std::uint32_t count);

// One actor of a fire (P0b): where it is made, which way it faces (none: the create's own unturned), how long after
// the fire, and the index in `foes` it is aimed at (-1: none).
struct MakeOrder {
    Vec3 at{};
    std::optional<float> yaw;
    std::uint32_t delay_ms = 0;
    int target = -1;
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
};

class Attribution {
public:
    // `frozen_pct` (P2c shatter, Row::frozen_pct): its hit on a frozen enemy at that percent instead (0: pct always).
    void Made(std::uint64_t actor, std::uint64_t fire, std::uint32_t pct, std::uint32_t frozen_pct = 0);
    void Gone(std::uint64_t actor);
    void Clear() { made_.clear(); }
    bool Holds(std::uint64_t actor) const { return made_.count(actor) != 0; }
    std::size_t Size() const { return made_.size(); }
    // The Life step's sum on `life` whose record names `attacker` (0: none or unreadable). `frozen`: `life`'s enemy is
    // frozen now (CoopRogueCombos::FrozenSlot).
    Judged Judge(std::uint64_t life, std::uint64_t attacker, std::int32_t sum, std::uint64_t our_link_life,
                 bool pvp, bool frozen = false) const;

private:
    struct Entry {
        std::uint64_t fire = 0;
        std::uint32_t pct = 100;
        std::uint32_t frozen_pct = 0;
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
