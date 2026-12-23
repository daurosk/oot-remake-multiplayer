// SPDX-License-Identifier: GPL-3.0-or-later
// fix-boss-guest-stun-0152: another player's stun on our enemy or boss, made by the game's own condition.
//
// An item's stun (the boomerang, the hookshot, the hammer, a Deku Nut, a light arrow) is not in the hit record: the
// weapon starts a bad condition on the struck actor, and the actor's own AI interrupts on that condition (Big Octo's
// InterruptBoomerang, Lizalfos's InterruptHookshot, InterruptLightChemical). The owner replayed the hit record only
// (Sync::ReplayStuns), which starts no condition, so its boss was never stunned. The stun's DAMAGE of 0 now names the
// item (its cause) and the owner starts the same condition through the game's own start request (CoopStatus::RequestBit).
// The game's own start check still judges it: a kind whose settings do not take the condition is not stunned.
#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/protocol/messages.hpp"  // DamageCause, HitRecord
#include "coop_hit_replay.h"           // kRecKind
#include "coop_pvp_native.h"           // StunKindOf
#include "coop_rogue_items.h"          // kStrikeBlade
#include "coop_status.h"

namespace CoopStunStart {

// The game's bad condition types an item starts (coop_pvp_native.h BadCondition).
inline constexpr int kLightShock = 6, kBoomerang = 7, kHookshot = 8, kHammer = 9;

// The condition an item of this DamageCause starts; nothing: the item stuns by where it lands (a bomb, a seed, an
// arrow, a sword), which the replayed record brings.
constexpr std::optional<int> ConditionOfCause(std::uint8_t cause) {
    using C = coop::protocol::DamageCause;
    switch (static_cast<C>(cause)) {
    case C::boomerang: return kBoomerang;
    case C::hookshot: return kHookshot;
    case C::hammer: return kHammer;
    case C::nut:
    case C::light_arrow: return kLightShock;
    default: return std::nullopt;
    }
}

// The item a stun's record names by its kind words (0: neither the boomerang's nor a nut's).
inline std::uint8_t CauseOfRecord(const coop::protocol::HitRecord& record) {
    switch (CoopPvpNative::StunKindOf(record[CoopHitReplay::kRecKind], record[CoopHitReplay::kRecKind + 1])) {
    case CoopPvpNative::StunKind::boomerang:
        return static_cast<std::uint8_t>(coop::protocol::DamageCause::boomerang);
    case CoopPvpNative::StunKind::nut: return static_cast<std::uint8_t>(coop::protocol::DamageCause::nut);
    default: return 0;
    }
}

// guest-stun-2: the damage type (CoopHitReplay::kRecTypes) of an item; 0: more than one or none (a sword, magic).
constexpr std::uint32_t TypeOfCause(std::uint8_t cause) {
    using C = coop::protocol::DamageCause;
    switch (static_cast<C>(cause)) {
    case C::arrow:
    case C::fire_arrow:
    case C::ice_arrow:
    case C::light_arrow: return CoopHitReplay::kTypeArrow;
    case C::seed: return CoopHitReplay::kTypeSeed;
    case C::bomb: return CoopHitReplay::kTypeBomb;
    case C::nut: return CoopHitReplay::kTypeBody;
    case C::boomerang: return CoopHitReplay::kTypeBoomerang;
    case C::hookshot: return CoopHitReplay::kTypeHookshot;
    case C::hammer: return CoopHitReplay::kTypeHammer;
    default: return 0;
    }
}

// A told stun's record with its item's type in it, when the record names no type itself (the game's own word wins).
inline void NameType(coop::protocol::HitRecord& record, std::uint8_t cause) {
    if (const std::uint32_t type = TypeOfCause(cause); type != 0 && CoopHitReplay::TypesOf(record) == 0) {
        record[CoopHitReplay::kRecTypes] = 1u << type;
    }
}

// The stunning item a hit's damage type names (each is one item only); 0: another type.
inline std::uint8_t CauseOfType(const coop::protocol::HitRecord& record) {
    using C = coop::protocol::DamageCause;
    for (const C cause : {C::boomerang, C::hookshot, C::hammer}) {
        const auto c = static_cast<std::uint8_t>(cause);
        if (CoopHitReplay::HasType(record, TypeOfCause(c))) return c;
    }
    return 0;
}

// Guess E: a hit whose attacker the game names as nobody, or as an enemy (a boss's own part passing it on), is ours when
// its damage type is an item of ours that is out (the boomerang, the hookshot) or in our Link's hand (the hammer) now.
// 0: not ours. Never asked when the attacker is another actor (another player's puppet or shot); what
// keeps other players' boomerangs and hookshots out is that their copies here are model-only and hit nothing. (The caller's
// Sync::SetShotHitNear guard does not see these items: they come back, so they are removed as gone, never as hit.)
inline std::uint8_t OursByType(const coop::protocol::HitRecord& record, bool boomerang_out, bool hook_out,
                               bool hammer_held) {
    using C = coop::protocol::DamageCause;
    const std::uint8_t cause = CauseOfType(record);
    switch (static_cast<C>(cause)) {
    case C::boomerang: return boomerang_out ? cause : std::uint8_t{0};
    case C::hookshot: return hook_out ? cause : std::uint8_t{0};
    case C::hammer: return hammer_held ? cause : std::uint8_t{0};
    default: return 0;
    }
}

// The item of our Link's own hit that neither a shot nor the record names: the hookshot while it is out (never for a
// blade's strength byte), else the hammer when that is the piece in his hand (it is no shot and has no kind words, and
// its strength byte is not known, so any byte will do). 0: a sword, a stick, nothing known.
inline std::uint8_t CauseOfHeld(std::uint32_t strength, bool hook_out, std::string_view piece) {
    using C = coop::protocol::DamageCause;
    if (hook_out && (strength & 0xffu) != CoopRogueItems::kStrikeBlade) return static_cast<std::uint8_t>(C::hookshot);
    if (CoopPvpNative::WeaponOf(piece) == CoopPvpNative::kWeaponHammer) return static_cast<std::uint8_t>(C::hammer);
    return 0;
}

// The item of a stun told to us: the cause its DAMAGE carries, else (an older game: unknown) its record's words.
inline std::uint8_t CauseOf(std::uint8_t told, const std::optional<coop::protocol::HitRecord>& record) {
    return told != 0 || !record ? told : CauseOfRecord(*record);
}

// King Dodongo's stun is a bomb he swallowed. His AI's inhale plays 'Inhale_Start' and 'Inhale_Loop'.
inline bool IsKingDodongo(std::string_view name) { return name == "Enemy_DungeonBoss_Dodongo"; }
inline bool IsInhale(std::string_view animation) { return animation.find("Inhale") != std::string_view::npos; }

// The conditions to start, asked by the present thread and written on the game thread one frame (kWaitMs) after the
// record's replay: a condition already on (the replay or another player's stun started it) is not started again.
class Starts {
public:
    static constexpr std::uint64_t kWaitMs = 50;
    static constexpr std::uint64_t kDropMs = 1000;
    static constexpr std::size_t kMost = 32;

    void Ask(std::uint64_t actor, int type, std::string who, std::uint64_t now_ms) {
        std::lock_guard lock(mutex_);
        const bool waits = std::any_of(pending_.begin(), pending_.end(),
                                       [&](const Ask_& a) { return a.actor == actor && a.type == type; });
        if (!waits && pending_.size() < kMost) pending_.push_back({actor, type, now_ms, std::move(who)});
    }

    template <class Alive>
    std::vector<std::string> Run(CoopPuppet::Guest& guest, std::uint64_t now_ms, const Alive& alive) {
        std::vector<Ask_> due;
        {
            std::lock_guard lock(mutex_);
            for (auto it = pending_.begin(); it != pending_.end();) {
                const std::uint64_t age = now_ms > it->at_ms ? now_ms - it->at_ms : 0;
                if (age < kWaitMs) {
                    ++it;
                    continue;
                }
                if (age <= kDropMs) due.push_back(std::move(*it));
                it = pending_.erase(it);
            }
        }
        std::vector<std::string> lines;
        for (const Ask_& a : due) {
            if (!alive(a.actor)) continue;
            const std::string head = "boss stun: " + a.who + ": condition " + std::to_string(a.type);
            const auto now = CoopStatus::Read(guest, a.actor);
            if (!now) {
                lines.push_back(head + ": no Condition component, not started");
            } else if ((now->active >> a.type & 1u) != 0) {
                lines.push_back(head + " is on already, not started again");
            } else {
                const bool asked = CoopStatus::RequestBit(guest, a.actor, CoopStatus::kStartRequest, a.type);
                lines.push_back(head + (asked ? " asked of the game" : ": NOT written"));
            }
        }
        return lines;
    }

private:
    struct Ask_ {
        std::uint64_t actor = 0;
        int type = 0;
        std::uint64_t at_ms = 0;
        std::string who;
    };
    std::mutex mutex_;
    std::vector<Ask_> pending_;
};
inline Starts& TheStarts() {
    static Starts s;
    return s;
}

}  // namespace CoopStunStart
