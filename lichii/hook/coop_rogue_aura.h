// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage: every non-weapon upgrade shows a lasting look on the player's Link (design-trial-upgrade-aura-0144).
// Pure (no emulator code): the table of which upgrade lights what, and the Keeper that keeps a body's leaves playing.
//
// The mechanism (design section 2, F1-F4): Link's states are containers of per-body-part LEAF keys of his own effect
// user (Chemical_Fire > 右前腕 / 左前腕, Wet_Shoulder > 水ポタ_肩_左 / _右, ...). A leaf started alone is one small body
// part of the game's own effect. Each upgrade maps to one KIND; each kind owns one body part and its 1-2 leaf keys. The
// Keeper keeps every owned kind's leaves playing on one body: every kCheckMs it asks the game whether a leaf plays
// (find); one that does not is searched and started (emit) on our own handle; a kind that goes is killed by that
// handle only. A leaf the body's user does not have (search fails: N1 false, or an adult-only leaf on a child) is said
// once and not asked again on that body. A new body (a load, a room, an age change) starts everything again.
//
// Phase 1: the Keeper and the Power / Tide kinds. Phase 3: all 8 kinds, the combo rule and the grants (data only).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_rogue_arsenal.h"  // kRows: the combo rule (partner_a / partner_b)
#include "coop_rogue_level.h"    // kGrant*: the grant rows that light a kind

namespace CoopRogueAura {

// A kind of upgrade = a bit of PLAYER_EQUIP component 20 (P2) and one body part.
enum class Kind : std::uint8_t { power, tide, stride, arsenal, frost, guard, life, magic };
inline constexpr std::size_t kKinds = 8;
using Kinds = std::uint16_t;  // bit k = Kind k

constexpr Kinds Bit(Kind k) {
    return static_cast<Kinds>(1u << static_cast<unsigned>(k));
}

constexpr std::string_view KindName(Kind k) {
    constexpr std::array<std::string_view, kKinds> names{"power", "tide", "stride", "arsenal",
                                                          "frost", "guard", "life",  "magic"};
    return names[static_cast<std::size_t>(k)];
}

// One leaf key of Link's effect user (the same name on Player and Player_Adult unless adult_only, design F2).
struct Leaf {
    Kind kind;
    std::string_view key;
    bool adult_only = false;
    std::uint32_t pulse_ms = 0;  // 0: lasting; else a one-shot started again at most this often
    // P4: a game leaf shown only while every lasting leaf of its kind is refused on this body (the pack's Coop_Aura_*
    // key is missing: an older pack, no pack): the kind then pulses as before P4 instead of showing nothing.
    bool fallback = false;
};

// Design 4.5 (CHOICES, tuned on the owner's look: N3); fix-trial-effects-show-0152: every kind but Frost wears a pack
// key (tools/puppet_pack/weapon_looks.py AURAS; Guard: power_looks.py, design-trial-powers-0152 F3; one key on Player and on Player_Adult). The game's own leaves the
// aura first used show nothing outside Link's state: the forearm fire is '@Blank', the shoulder water emits by the
// shoulder wet rate (0 when dry), the belt fire pauses outside a burn, the heel steam rides the scorching run row; the
// pack copies each with fixed values. The ice (Player_Adult only) is the game's. Guard / Life / Magic's game one-shots
// pulse only as the fallback (no pack key: an older pack).
inline constexpr std::array kLeaves{
    Leaf{Kind::power, "Coop_Aura_Power"},      // Chemical_Fire's small burn at both wrists
    Leaf{Kind::tide, "Coop_Aura_Tide"},        // Wet_Shoulder: water off both shoulders, any wet rate
    Leaf{Kind::stride, "Coop_Aura_Stride"},    // ScorchingDamage's run row: wisps at both heels
    Leaf{Kind::arsenal, "Coop_Aura_Arsenal"},  // Chemical_Fire's 腰: a small flame at the belt (a lit fuse)
    Leaf{Kind::frost, "右手氷", true},         // Condition_Frozen > 簡易凍結: ice on the right hand (adult)
    Leaf{Kind::frost, "左手氷", true},         // Condition_Frozen > 簡易凍結: ice on the left hand (adult)
    Leaf{Kind::guard, "Coop_Power_GuardHands", false, 6000},  // Nayru's glow at both hands, a one-shot. Never the ward's
                                                              // crystal: that is there only while hits are blocked
    Leaf{Kind::life, "Coop_Aura_Life"},        // the heart refill glow (a one-shot: the Keeper finds it and pulses it)
    Leaf{Kind::magic, "Coop_Aura_Magic"},      // the magic refill glow (the same), at the upper chest
    Leaf{Kind::guard, "NayruTrigger_01_L", false, 6000, true},
    Leaf{Kind::guard, "NayruTrigger_01_R", false, 6000, true},
    Leaf{Kind::life, "Healing_HP_Full_01", false, 8000, true},
    Leaf{Kind::magic, "Healing_MP_Full_01", false, 8000, true},
};
inline constexpr std::size_t kLeavesMax = 16;  // the game block's handles (8 kinds x 2 leaves)
static_assert(kLeaves.size() <= kLeavesMax);

// Which upgrade row lights which kinds (design 4.5). The rows below are the arsenal's non-combo, non-item rows; a combo
// is not listed: it wears the kinds of BOTH partners it replaced (KindsOf, from its partner_a / partner_b in kRows),
// so a look never vanishes when two rows merge. NO AURA (named): Kind::item rows (their piece wears the weapon look).
struct RowKinds {
    std::string_view id;
    Kinds kinds;
};
inline constexpr std::array kRowKinds{
    RowKinds{"might", Bit(Kind::power)},
    RowKinds{"haste", Bit(Kind::tide)},
    RowKinds{"swiftness", Bit(Kind::stride)},
    RowKinds{"magnet", Bit(Kind::stride)},
    RowKinds{"bomb_bloom", Bit(Kind::arsenal)},
    RowKinds{"megaton_tremor", Bit(Kind::arsenal)},
    RowKinds{"dins_ember", Bit(Kind::arsenal)},
    RowKinds{"nut_burst", Bit(Kind::arsenal)},
    RowKinds{"chu_pack", Bit(Kind::arsenal)},
    RowKinds{"bloom", Bit(Kind::arsenal)},
    RowKinds{"ice_arrow", Bit(Kind::frost)},
    RowKinds{"fortitude", Bit(Kind::guard)},
    RowKinds{"nayrus_ward", Bit(Kind::guard)},
    RowKinds{"heart_vessel", Bit(Kind::life)},
    RowKinds{"fairys_favor", Bit(Kind::life)},
    RowKinds{"magic_font", Bit(Kind::magic)},
    RowKinds{"great_fairys_gift", Bit(Kind::magic)},
    // design-trial-cool-abilities-0152 P2's rows
    RowKinds{"storm_call", Bit(Kind::arsenal)},
    RowKinds{"frost_nova", Bit(Kind::frost)},
    RowKinds{"fire_trail", Bit(Kind::arsenal)},
    RowKinds{"spin_tempest", Bit(Kind::arsenal)},
    RowKinds{"farores_step", Bit(Kind::guard)},
    RowKinds{"boomerang_orbit", Bit(Kind::arsenal)},
    RowKinds{"fairy_guardian", Bit(Kind::life)},
    // design-trial-momentum-0153 P2's rows. (stride is also Momentum's own look, a level over 0: SetMomentumLook; so
    // none of these lights it, else the wisps would not say the level is gone)
    RowKinds{"goron_tumble", Bit(Kind::power)},
    RowKinds{"full_stride", Bit(Kind::tide)},
    RowKinds{"sure_footing", Bit(Kind::guard)},
};

// NO AURA (named, design-trial-six-merge-0153 section 2): a kit's bonus and a pot's drop light nothing (a drop plays its
// row's own look once).
inline constexpr std::array<std::string_view, 3> kRowsNone{"kit_magic", "power_flash", "power_ember"};

constexpr Kinds KindsOfBase(std::string_view row_id) {
    for (const RowKinds& r : kRowKinds) {
        if (r.id == row_id) {
            return r.kinds;
        }
    }
    return 0;
}

// A row's kinds; a combo: its two partners' kinds (design 4.5 combo rule). 0: no aura (an item row, unknown).
constexpr Kinds KindsOf(std::string_view row_id) {
    if (const Kinds k = KindsOfBase(row_id); k != 0) {
        return k;
    }
    for (const CoopRogueArsenal::Row& r : CoopRogueArsenal::kRows) {
        if (r.id == row_id && r.kind == CoopRogueArsenal::Kind::combo) {
            return static_cast<Kinds>(KindsOfBase(r.partner_a) | KindsOfBase(r.partner_b));
        }
    }
    return 0;
}

// The kinds of every arsenal row owned: `level(id)` > 0 = owned (combos included).
template <class LevelOf>
Kinds KindsOwned(const LevelOf& level) {
    Kinds k = 0;
    for (const CoopRogueArsenal::Row& r : CoopRogueArsenal::kRows) {
        if (level(r.id) > 0) {
            k |= KindsOf(r.id);
        }
    }
    return k;
}

// Grant rows of the level-up table (coop_rogue_level.h kGrant*) that light a kind (design 4.5 "grant:").
struct GrantKinds {
    std::uint8_t id;
    Kinds kinds;
};
inline constexpr std::array kGrantKinds{
    GrantKinds{CoopRogueLevel::kGrantDefence, Bit(Kind::guard)},  // Great Fairy's defence
    GrantKinds{CoopRogueLevel::kGrantHeart, Bit(Kind::life)},     // Heart Container
    GrantKinds{CoopRogueLevel::kGrantMagic, Bit(Kind::magic)},    // Great Fairy's magic
};
// NO AURA (named): grants that ARE a thing you see (arms, shields, Adult Link, Bottled Fairy, the Ice Arrow item the
// ice_arrow row gives: that row lights Frost) and the refill fillers (nothing held).
inline constexpr std::array kGrantsNone{
    CoopRogueLevel::kGrantBow,          CoopRogueLevel::kGrantSlingshot,    CoopRogueLevel::kGrantBombs,
    CoopRogueLevel::kGrantDekuShield,   CoopRogueLevel::kGrantHylianShield, CoopRogueLevel::kGrantMirrorShield,
    CoopRogueLevel::kGrantIceArrow,     CoopRogueLevel::kGrantBiggoron,     CoopRogueLevel::kGrantHammer,
    CoopRogueLevel::kGrantSticks,       CoopRogueLevel::kGrantBoomerang,    CoopRogueLevel::kGrantFairy,
    CoopRogueLevel::kGrantAdult,        CoopRogueLevel::kFillerHeart,       CoopRogueLevel::kFillerMagic,
    CoopRogueLevel::kFillerAmmo,
};

constexpr Kinds KindsOfGrant(std::uint8_t id) {
    for (const GrantKinds& g : kGrantKinds) {
        if (g.id == id) {
            return g.kinds;
        }
    }
    return 0;
}

// The kinds of every grant row held: `level(id)` > 0 = held.
template <class LevelOf>
Kinds KindsOwnedGrants(const LevelOf& level) {
    Kinds k = 0;
    for (const GrantKinds& g : kGrantKinds) {
        if (level(g.id) > 0) {
            k |= g.kinds;
        }
    }
    return k;
}

inline constexpr std::uint64_t kCheckMs = 500;     // each leaf asked this often
inline constexpr std::uint64_t kCountMs = 60'000;  // the count line
// A lasting leaf found ended within kQuickMs of its start kQuickTimes times in a row is a one-shot (its set ends at
// once: the heal glows, ~1.5 s): said once, then started again only every kOneShotPulseMs, not at every check.
inline constexpr std::uint64_t kQuickMs = 2'500;
inline constexpr std::uint8_t kQuickTimes = 3;
inline constexpr std::uint32_t kOneShotPulseMs = 8'000;

// One game call the Keeper wants. `leaf`: the index in kLeaves (its key, its own handle).
struct Op {
    enum class Type : std::uint8_t { find, search, emit, kill };
    Type type = Type::find;
    std::size_t leaf = 0;
    std::string_view Key() const { return kLeaves[leaf].key; }
};

class Keeper {
public:
    // Once a frame. `want`: the kinds to show (0: none: what plays is killed). `body`: the body's effect user (0: no
    // body now). `held`: no call now (a menu, an event, downed, a load): everything stays as it is.
    std::optional<Op> Step(std::uint64_t now_ms, Kinds want, std::uint64_t body, bool held) {
        now_ = now_ms;
        want_ = want;
        if (body != body_) {
            NewBody(body);
        }
        Count(now_ms);
        if (body_ == 0 || held || pending_) {
            return std::nullopt;
        }
        for (std::size_t i = 0; i < kLeaves.size(); ++i) {
            Slot& s = slots_[i];
            if (s.started && !Wanted(i)) {
                return Ask(Op{Op::Type::kill, i});
            }
        }
        for (std::size_t n = 0; n < kLeaves.size(); ++n) {
            const std::size_t i = (next_ + n) % kLeaves.size();
            Slot& s = slots_[i];
            if (!Wanted(i) || s.refused || now_ms < s.check_at) {
                continue;
            }
            s.check_at = now_ms + kCheckMs;
            if (const std::uint32_t pulse = Pulse(i); pulse != 0 && s.ever && now_ms < s.started_at + pulse) {
                continue;  // (a pulsed kind: started again only after its period)
            }
            next_ = (i + 1) % kLeaves.size();
            return Ask(Op{Op::Type::find, i});
        }
        return std::nullopt;
    }

    // The call Step or Done gave was made; `ok`: its x0 bit 0 (find: playing, search: found). The next call of the same
    // leaf, or nothing.
    std::optional<Op> Done(bool ok) {
        if (!pending_) {
            return std::nullopt;
        }
        const Op op = *pending_;
        pending_.reset();
        Slot& s = slots_[op.leaf];
        switch (op.type) {
        case Op::Type::find:
            s.playing = ok;
            Quick(op, ok);
            if (ok) {
                return std::nullopt;  // (ours, or the game's own state's same leaf: never a second)
            }
            return Wanted(op.leaf) ? Ask(Op{Op::Type::search, op.leaf}) : std::nullopt;
        case Op::Type::search:
            if (!ok) {
                s.refused = true;
                Say(s.said_refused, op, "not in this body's user");
                return std::nullopt;
            }
            Say(s.said_found, op, "found");
            return Wanted(op.leaf) ? Ask(Op{Op::Type::emit, op.leaf}) : std::nullopt;
        case Op::Type::emit:
            if (s.ever) {
                ++restarted_[static_cast<std::size_t>(kLeaves[op.leaf].kind)];
            }
            s.started = true;
            s.ever = true;
            s.playing = true;
            s.started_at = now_;
            Say(s.said_started, op, "started");
            return std::nullopt;
        case Op::Type::kill:
            s.started = false;
            s.playing = false;
            s.check_at = 0;
            Say(s.said_killed, op, "killed");
            return std::nullopt;
        }
        return std::nullopt;
    }

    // The call was not made (asked again at the next check).
    void Dropped() {
        if (pending_) {
            slots_[pending_->leaf].check_at = 0;
        }
        pending_.reset();
    }

    // Something wanted or still playing of ours (the caller keeps stepping).
    bool Busy() const {
        if (want_ != 0 || pending_) {
            return true;
        }
        for (const Slot& s : slots_) {
            if (s.started) {
                return true;
            }
        }
        return false;
    }

    std::vector<std::string> TakeLines() { return std::exchange(lines_, {}); }

    // The body was made again or went (its effects with it): everything forgotten, nothing killed.
    void Forget() { NewBody(0); }

    std::uint64_t Body() const { return body_; }
    std::optional<Op> Pending() const { return pending_; }
    bool Started(std::size_t leaf) const { return slots_[leaf].started; }

private:
    struct Slot {
        bool started = false;   // our handle holds it (killed when its kind goes)
        bool ever = false;      // started once on this body (a later start is a restart)
        bool playing = false;   // the last find / emit said so
        bool refused = false;   // the body's user has no such key
        std::uint64_t check_at = 0;
        std::uint64_t started_at = 0;
        std::uint8_t quick = 0;  // ended within kQuickMs of its start, times in a row
        bool oneshot = false;    // so: pulsed every kOneShotPulseMs
        bool said_found = false, said_refused = false, said_started = false, said_killed = false, said_oneshot = false;
    };

    std::uint32_t Pulse(std::size_t leaf) const {
        if (kLeaves[leaf].pulse_ms != 0) {
            return kLeaves[leaf].pulse_ms;
        }
        return slots_[leaf].oneshot ? kOneShotPulseMs : 0;
    }

    // A find of a leaf we started: ended soon after its start again and again -> a one-shot (said once, then pulsed).
    void Quick(const Op& op, bool playing) {
        Slot& s = slots_[op.leaf];
        if (!s.started || s.oneshot || kLeaves[op.leaf].pulse_ms != 0) {
            return;
        }
        if (now_ >= s.started_at + kQuickMs) {
            s.quick = 0;  // (it lasted: a lasting leaf the game ended once, a cutscene, a load)
            return;
        }
        if (playing) {
            return;
        }
        if (++s.quick >= kQuickTimes) {
            s.oneshot = true;
            Say(s.said_oneshot, op,
                "ends at once (restarted " + std::to_string(s.quick) + " times within " + std::to_string(kQuickMs) +
                    " ms of a start): pulsed every " + std::to_string(kOneShotPulseMs / 1000) + " s");
        }
    }

    bool Wanted(std::size_t leaf) const {
        const Kind kind = kLeaves[leaf].kind;
        if ((want_ & Bit(kind)) == 0) {
            return false;
        }
        if (!kLeaves[leaf].fallback) {
            return true;
        }
        for (std::size_t i = 0; i < kLeaves.size(); ++i) {  // (a fallback: only once the lasting key is refused)
            if (kLeaves[i].kind == kind && !kLeaves[i].fallback && !slots_[i].refused) {
                return false;
            }
        }
        return true;
    }

    std::optional<Op> Ask(Op op) {
        pending_ = op;
        return op;
    }

    void NewBody(std::uint64_t body) {
        body_ = body;
        slots_ = {};   // the old body's effects went with it: forgotten, not killed
        pending_.reset();
        next_ = 0;
    }

    void Say(bool& said, const Op& op, std::string_view what) {
        if (!said) {
            said = true;
            lines_.push_back("aura " + std::string(KindName(kLeaves[op.leaf].kind)) + " " + std::string(op.Key()) + ": " +
                             std::string(what));
        }
    }

    void Count(std::uint64_t now_ms) {
        if (count_at_ == 0) {
            count_at_ = now_ms + kCountMs;
            return;
        }
        if (now_ms < count_at_) {
            return;
        }
        count_at_ = now_ms + kCountMs;
        bool any = want_ != 0;
        std::size_t playing = 0;
        for (const Slot& s : slots_) {
            playing += s.playing && s.started ? 1 : 0;
            any = any || s.started;
        }
        if (any) {
            static constexpr char kHex[] = "0123456789abcdef";
            std::string line = "aura: kinds 0x";
            line += kHex[(want_ >> 4) & 0xf];
            line += kHex[want_ & 0xf];
            line += ", playing " + std::to_string(playing) + ", restarted in 60 s:";
            for (std::size_t k = 0; k < kKinds; ++k) {
                if ((want_ & (1u << k)) != 0) {
                    line += " " + std::string(KindName(static_cast<Kind>(k))) + " " + std::to_string(restarted_[k]);
                }
            }
            lines_.push_back(std::move(line));
        }
        restarted_ = {};
    }

    std::array<Slot, kLeaves.size()> slots_{};
    std::array<std::uint32_t, kKinds> restarted_{};
    std::optional<Op> pending_;
    std::vector<std::string> lines_;
    std::uint64_t body_ = 0;
    std::uint64_t now_ = 0;
    std::uint64_t count_at_ = 0;
    std::size_t next_ = 0;
    Kinds want_ = 0;
};

}  // namespace CoopRogueAura
