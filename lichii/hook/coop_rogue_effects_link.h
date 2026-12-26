// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue), phase P1a (design-rogue-arsenal "Phase P1a", appendix A2 / A3): the Link-side
// rows of the ONE table (coop_rogue_arsenal.h) as pure rules. No emulator code: tests/lichii/rogue_effects_link_test.cpp.
// The game's side is coop_rogue_effects_link_game.h.
//
// - Loadout: the key / scale / vitals rows our Link owns, each at its level (the make rows are the Runner's,
//   coop_rogue_effects.h). Each Step says what to do now (Orders): a ward up or down, life / max / magic to write,
//   one-shot looks (keys) to start on our Link's own effect user.
//     nayrus_ward      every cooldown (x Haste) a ward is up for amount ms: the game's NayruLove look, and while it is
//                      up our Link takes pct (0) of every hit (the Life step, LinkTakes).
//     fairys_favor     every cooldown (x Haste) amount quarter hearts mended (Healing_HP, Healing_HP_Full when it
//                      fills). At full life it waits, its timer kept ready.
//     great_fairys_gift at each new wave (Wave): magic given back, amount percent of the most (Healing_MP_Full), and a
//                      ward for ward_ms when the level has one.
//     might / fortitude percent of our hits on an enemy / of an enemy's hit on our Link (Mods; the Life step).
//     haste / bloom    the timers' cooldowns and the make rows' count (Mods; the Runner's Tune).
//     heart_vessel     amount hearts more, filled on the pick; taken back when the row goes (the dev command's off).
//     magic_font       amount percent of the most magic back every cooldown_ms (not a fired effect: no Haste);
//                      kit_magic (the Magic kit's bonus) the same, both together their sum.
// - Holds (design 4.1): nothing fires while our Link is downed, in an event, in a menu, in a load or in an enemy
//   form; a timer due then is kept ready, a wave's gift and a Heart Vessel wait. A ward up ends on its time even then.
// - Taken: a percent of a hit with the parts carried to the next hit (as CoopDifficulty::LinkTakes), so a 55%
//   Fortitude also counts on quarter-heart hits.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_rogue_arsenal.h"
#include "coop_rogue_effects.h"

namespace CoopRogueEffectsLink {

using Row = CoopRogueArsenal::Row;
using Hold = CoopRogueEffects::Hold;

inline constexpr std::int32_t kMostQuarters = 80;   // CHOICE: 20 hearts, the game's own most
inline constexpr std::int32_t kLeastQuarters = 4;   // CHOICE: a Heart Vessel taken back never leaves less than 1 heart
inline constexpr std::string_view kWardKey = "NayruLove";              // design fact 7
inline constexpr std::string_view kHealKey = "Healing_HP";             // design fact 7
inline constexpr std::string_view kHealFullKey = "Healing_HP_Full";    // design fact 7
inline constexpr std::string_view kMagicFullKey = "Healing_MP_Full";   // design fact 7
inline constexpr std::string_view kMagicKey = "Healing_MP";            // Magic Font's fill (the game's magic refill glow)
inline constexpr std::string_view kStepKey = "FaroreTrigger";  // design-trial-cool-abilities-0152 F7 (farores_step)
// design-trial-powers-0152 P1b. The start of a ward of its own (nayrus_ward, a combo's): the cast flash and the two
// sounds; goron_tumble's hit. The sounds are keys of our Link's SOUND user (its F10), each named as the game's own.
inline constexpr std::string_view kWardStartKey = "NayruTrigger";
inline constexpr std::string_view kWardStartSound = "NayruLove_Shoot";
inline constexpr std::string_view kWardEndSound = "NayruLove_End";
inline constexpr std::string_view kStepSound = "Magic_Farore_WarpStart";
inline constexpr std::string_view kHealSound = "Healing_HP";
inline constexpr std::string_view kHealFullSound = "Healing_HP_Full";
inline constexpr std::string_view kMagicFullSound = "Healing_MP_Full";
inline constexpr std::string_view kTumbleKey = "Coop_Power_Tumble";
inline constexpr std::string_view kTumbleSound = "JumpAttack";

// How long a started look or sound may play (its design N1, N5: a set or a sound may be endless, the game's files do not
// say): then our handle is killed, which does nothing to one that ended by itself.
inline constexpr std::uint32_t kLookLifeMs = 3000;
inline constexpr std::uint32_t kFireFeetLifeMs = 1000;    // fire_trail: a fire at the feet a second (Row::look_gap_ms)
inline constexpr std::uint32_t kSoundLifeMs = 1000;
inline constexpr std::uint32_t kSoundTuneLifeMs = 3000;   // CHOICE: a heal or a cast is one tune: not cut (as CoopLinkSound::kLongestMs)
std::uint32_t LookLife(std::string_view key);
std::uint32_t SoundLife(std::string_view key);

// The handles our looks (or sounds) are started on, each with the time it is killed at.
template <std::size_t N>
class Handles {
public:
    // The handle for a new start: a free one, else the one whose time comes first (Alive: killed before it is taken).
    std::size_t Pick() const {
        std::size_t best = 0;
        for (std::size_t i = 0; i < N; ++i) {
            if (until_[i] == 0) {
                return i;
            }
            if (until_[i] < until_[best]) {
                best = i;
            }
        }
        return best;
    }
    bool Alive(std::size_t i) const { return until_[i] != 0; }
    void Started(std::size_t i, std::uint64_t now_ms, std::uint32_t life_ms) { until_[i] = now_ms + life_ms; }
    void Killed(std::size_t i) { until_[i] = 0; }
    // One whose time is over.
    std::optional<std::size_t> Due(std::uint64_t now_ms) const {
        for (std::size_t i = 0; i < N; ++i) {
            if (until_[i] != 0 && now_ms >= until_[i]) {
                return i;
            }
        }
        return std::nullopt;
    }
    bool Any() const {
        for (const std::uint64_t u : until_) {
            if (u != 0) {
                return true;
            }
        }
        return false;
    }

private:
    std::array<std::uint64_t, N> until_{};  // 0: free
};

// What the owned upgrades make of the run's numbers (appendix A3).
struct Mods {
    std::uint32_t might_pct = 100;       // our hits on an enemy
    std::uint32_t fortitude_pct = 100;   // an enemy's hit on our Link
    std::uint32_t haste_permille = 1000; // every effect timer's cooldown
    std::uint32_t bloom_permille = 1000; // the make rows' cooldown
    std::uint32_t bloom_extra = 0;       // the make rows: this many more a fire
    std::int32_t vessel_quarters = 0;    // hearts added, in quarters
    std::uint32_t font_pct = 0;          // magic back every font_every_ms, percent of the most
    std::uint32_t font_every_ms = 0;
    // P2: iron_hide's every nth enemy hit dropped (0: none); embrace owned; magnet's reach (decimetres, 0: none) and
    // swiftness' percent (100: none), both N5 guesses (trial rows).
    std::uint32_t iron_every = 0;
    bool embrace = false;
    std::uint32_t magnet_dm = 0;
    std::uint32_t stride_pct = 100;
    // P2c shatter's partner ice_arrow: our Link's own hits on a frozen enemy (100: none; the Life step, with Might).
    std::uint32_t frost_pct = 100;
    // design-trial-momentum-0153, the rows on Momentum: sure_footing (the levels a hit takes, 0: all), full_stride (ms of one more actor a
    // fire after reaching the top, 0: none), goron_tumble (its least gap in ms before Haste, 0: not owned; its reach).
    int hit_levels = 0;
    std::uint32_t full_stride_ms = 0;
    std::uint32_t tumble_ms = 0;
    std::uint32_t tumble_dm = 0;
    // A timed Link row's cooldown with Haste (haste_permille: the rows' and every Bonus' together).
    std::uint32_t Cooldown(std::uint32_t ms) const;
    // The period of a ward (Nayru's Ward, a combo's own): the same with the wards' own floor (kWardFloorPermille).
    std::uint32_t WardCooldown(std::uint32_t ms) const;
    // The Runner's make rows: Haste x Bloom, in thousandths.
    std::uint32_t MakePermille() const;
};

// design-trial-six-merge-0153 0.3: what something else than a row makes of the same numbers (Momentum, a shrine): each
// source has its own Bonus, multiplied into the rows' numbers in Loadout::mods(), then capped (Capped).
struct Bonus {
    std::uint32_t might_pct = 100;
    std::uint32_t fortitude_pct = 100;
    std::uint32_t haste_permille = 1000;
    std::uint32_t stride_pct = 100;
    std::int32_t vessel_quarters = 0;  // added
};
enum class Source : std::uint8_t { momentum, shrine, spare_a, spare_b };
inline constexpr std::size_t kSources = 4;
// The caps on rows and Bonuses together. No row alone is past one; iron_hide is at 40
// (tests/lichii/rogue_effects_link_test.cpp).
inline constexpr std::uint32_t kMightMostPct = 250;
inline constexpr std::uint32_t kFortitudeLeastPct = 40;
inline constexpr std::uint32_t kHasteLeastPermille = 500;
inline constexpr std::uint32_t kBloomLeastPermille = 500;
inline constexpr std::uint32_t kStrideMostPct = 150;
inline constexpr std::int32_t kBonusVesselMost = 12;  // quarters, every Bonus' together (mods())
// A ward's period never shrinks under this: Nayru's Ward L5 (3 s every 12 s) stays up at most 40 % of the time (the
// balance sheet's rule 4, tests/lichii/rogue_balance_test.cpp).
inline constexpr std::uint32_t kWardFloorPermille = 625;
Mods Capped(Mods m);

// Our Link's life and magic as read this frame (quarter hearts; magic in the game's own units).
struct Vitals {
    std::int32_t life = 0;
    std::int32_t max = 0;
    std::optional<std::int32_t> mp;      // none: no magic record found
    std::optional<std::int32_t> mp_max;  // none: not known
};

struct Orders {
    std::optional<std::uint32_t> ward_up_ms;  // a ward (re)started: up this long from now
    bool ward_end = false;                    // the ward is down now
    std::optional<std::int32_t> life;         // writes into our Link's records
    std::optional<std::int32_t> max;
    std::optional<std::int32_t> mp;
    std::vector<std::string_view> keys;       // one-shot looks on our Link's effect user
    std::vector<std::string_view> sounds;     // ... and sounds on his sound user (design-trial-powers-0152 P1b)
    bool ward_moved = false;                  // the ward's end is WardUntil now: the party's pause stands its time still
    std::vector<std::string> lines;           // what happened (logged by the caller)
    bool Any() const { return ward_up_ms || ward_end || life || max || mp || !keys.empty() || !sounds.empty(); }
};

class Loadout {
public:
    enum class Armed : std::uint8_t { ok, unknown, not_live, make };
    // Owns `id` at `level` (clamped to the row's levels); owned already: the new level. A make row is the Runner's.
    Armed Arm(std::string_view id, int level);
    // Every row goes; a ward that is up ends at the next Step, the hearts of a Heart Vessel are taken back then.
    void Disarm();
    void Disarm(std::string_view id);  // one row (P2: a combo replaces its partners)
    bool On() const { return !owned_.empty(); }
    // Still something to do: rows owned, a ward to end, hearts to take back.
    // (a Bonus' hearts to add count too: they need no row)
    bool Busy() const { return On() || ward_on_ || vessel_target_ != 0 || mods().vessel_quarters != 0; }
    int Level(std::string_view id) const;  // 0: not owned
    Mods mods() const;
    // A source's Bonus from now on (a default Bonus: none). Not a row: Disarm leaves it.
    void SetBonus(Source source, const Bonus& bonus) { bonus_[static_cast<std::size_t>(source)] = bonus; }
    std::string Show() const;              // "nayrus_ward 2, might 1" (none: empty)
    // A new wave began (the hordes' director; the dev command /rogue wave).
    void Wave() { wave_ = true; }
    bool WavePending() const { return wave_; }
    // A scene swap (design 4.4): every timer at a full cooldown from `now_ms`, a ward up ends.
    void Rearm(std::uint64_t now_ms);
    bool WardOn() const { return ward_on_; }
    // P2b embrace: true once each time it becomes ready (its pick, a new wave); the Life step then holds it until a
    // killing blow is turned (Embraced: the ward and the fill come at the next Step).
    bool TakeEmbraceReady() { return std::exchange(embrace_new_, false); }
    void Embraced() { embraced_ = true; }
    // design-trial-cool-abilities-0152 P2 farores_step: the next enemy hit on our Link may be dropped now (owned, its
    // cooldown x Haste passed, nothing held, not in a form), as of the last Step; the Life step dropped one
    // (Stepped: the ward and its look come at the next Step, the cooldown starts there).
    bool StepReady() const { return step_ready_; }
    void Stepped() { stepped_ = true; }
    std::uint64_t WardUntil() const { return ward_until_; }  // (moved on by a party's pause: Orders::ward_moved)
    // What is due at `now_ms`. `vitals`: none while our Link's records cannot be read (no heal, gift or vessel then).
    Orders Step(std::uint64_t now_ms, const Hold& hold, const std::optional<Vitals>& vitals);

private:
    struct Owned {
        const Row* row = nullptr;
        int level = 1;
        std::optional<std::uint64_t> last;  // the last fire (or re-arm); none: ready
    };
    Owned* Find(std::string_view id);
    const Owned* Find(std::string_view id) const;
    bool Due(const Owned& o, std::uint64_t now_ms, std::uint32_t cooldown) const;
    // `own`: a ward that is the row's own point (nayrus_ward, a combo's), with its cast flash and sounds; else a short
    // one beside another look (a heal, a dodge), silent.
    void StartWard(Orders& out, std::uint64_t now_ms, std::uint32_t ms, bool own = false);

    std::vector<Owned> owned_;
    bool ward_on_ = false;
    bool ward_own_ = false;           // the ward up was cast (StartWard's own): its end has a sound
    std::uint64_t ward_until_ = 0;
    std::uint64_t step_ms_ = 0;       // the last Step (a party's pause moves a ward's end by the time between two)
    bool wave_ = false;
    std::int32_t vessel_ = 0;         // quarters of max we added and still hold
    std::int32_t vessel_target_ = 0;  // the Heart Vessel's quarters last put in force
    std::optional<std::uint64_t> font_last_;
    bool embrace_new_ = false;
    bool embraced_ = false;
    bool step_ready_ = false;
    bool stepped_ = false;
    std::array<Bonus, kSources> bonus_{};
};

// farores_step between the two threads: the Step publishes the Loadout's StepReady, the Life step takes it for one hit.
// One word, so a ready published again before the Step has seen the taken one (TakeUsed) cannot be taken twice.
class StepGate {
public:
    void Publish(bool ready) {
        std::uint8_t from = ready ? kNone : kReady;
        word_.compare_exchange_strong(from, ready ? kReady : kNone, std::memory_order_acq_rel);  // (used: kept)
    }
    bool Ready() const { return word_.load(std::memory_order_acquire) == kReady; }
    // The Life step: true for the one hit that is dropped.
    bool Take() {
        std::uint8_t from = kReady;
        return word_.compare_exchange_strong(from, kUsed, std::memory_order_acq_rel);
    }
    // The Step: a hit was dropped since the last one (Loadout::Stepped).
    bool TakeUsed() {
        std::uint8_t from = kUsed;
        return word_.compare_exchange_strong(from, kNone, std::memory_order_acq_rel);
    }

private:
    static constexpr std::uint8_t kNone = 0, kReady = 1, kUsed = 2;
    std::atomic<std::uint8_t> word_{kNone};
};

// `pct` percent of a hit `sum`, the parts of a point carried in `carry` (hundredths, below 100) to the next hit.
// A heal (0 or less) and 100 percent pass as they are.
std::int32_t Taken(std::int32_t sum, std::uint32_t pct, std::int32_t& carry);

}  // namespace CoopRogueEffectsLink
